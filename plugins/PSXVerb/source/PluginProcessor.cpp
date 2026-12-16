#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace
{

constexpr double kTwoPi = 6.28318530717958647692;
constexpr uint32_t kSpuRamBytes = 0x80000u; // 512 KB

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
    int64_t r = idx % static_cast<int64_t>(len);
    if (r < 0) r += static_cast<int64_t>(len);
    return static_cast<size_t>(r);
}

inline uint32_t nextXorshift(uint32_t& state) noexcept
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    if (state == 0) state = 1;
    return state;
}

inline double ditherOffset(uint32_t& state) noexcept
{
    return (static_cast<double>(nextXorshift(state)) - 2147483648.0) * 1.1e-38;
}

// Compute approximate LFSR noise toggle frequency (Hz) from PSXSPX formula.
inline double estimateNoiseHz(int shift, int stepVal) noexcept
{
    const double reload = static_cast<double>(0x20000u >> juce::jlimit(0, 15, shift));
    const double ticksPerShift = std::max(1.0, reload / static_cast<double>(std::max(1, stepVal)));
    return 44100.0 / (2.0 * ticksPerShift);
}

// Convert PS1 VxPitch (0x0000..0x4000) to ratio (0.25x..4.0x, never mutes at 0).
inline double vxPitchToRatio(int raw) noexcept
{
    return juce::jlimit(0.25, 4.0, static_cast<double>(raw) / 4096.0);
}

// Convert PS1 VxPitch (0x0000..0x4000) to hex + semitone readout.
inline juce::String formatVxPitch(int raw)
{
    const double ratio = vxPitchToRatio(raw);
    const double st = 12.0 * std::log2(ratio);
    char buf[48] {};
    if (std::abs(st) < 0.05)
        std::snprintf(buf, sizeof(buf), "%04Xh (0.0 st)", raw & 0xFFFF);
    else
        std::snprintf(buf, sizeof(buf), "%04Xh (%+.1f st)", raw & 0xFFFF, st);
    return buf;
}

inline juce::String formatHex16(int raw)
{
    char buf[16] {};
    std::snprintf(buf, sizeof(buf), "%04Xh", static_cast<unsigned>(raw & 0xFFFF));
    return buf;
}

inline juce::String formatSignedPct(int raw)
{
    const double pct = static_cast<double>(raw) / 327.68;
    char buf[16] {};
    std::snprintf(buf, sizeof(buf), "%+.0f%%", pct);
    return buf;
}

inline juce::String formatGainDb(float gain)
{
    if (gain <= 1e-4f) return "-inf dB";
    const float db = 20.0f * std::log10(gain);
    char buf[24] {};
    std::snprintf(buf, sizeof(buf), "%+.1f dB", db);
    return buf;
}

inline juce::String formatFreqHz(float hz)
{
    if (hz >= 1000.0f)
        return juce::String(hz * 0.001f, 2) + " kHz";
    return juce::String(juce::roundToInt(hz)) + " Hz";
}

inline juce::String formatApfDelay(int raw)
{
    const double ms = static_cast<double>(juce::jlimit(0, 0x0FFF, raw)) * 4.0 * 1000.0 / 22050.0;
    char buf[32] {};
    std::snprintf(buf, sizeof(buf), "%04Xh (%d ms)", static_cast<unsigned>(raw & 0xFFFF), static_cast<int>(std::llround(ms)));
    return buf;
}

inline juce::String formatMbase(int raw)
{
    const uint32_t baseBytes = static_cast<uint32_t>(juce::jlimit(0, 0xFFFF, raw)) * 8u;
    const double kb = (baseBytes < kSpuRamBytes) ? (static_cast<double>(kSpuRamBytes - baseBytes) / 1024.0) : 0.0;
    char buf[40] {};
    std::snprintf(buf, sizeof(buf), "%04Xh (%.1f KB)", static_cast<unsigned>(raw & 0xFFFF), kb);
    return buf;
}

// Exact PSXSPX register metadata for the 32 registers at 1F801DC0h..1F801DFEh.
struct RegMeta
{
    PluginProcessor::Param param;
    const char* name;
    const char* port;
    const char* desc;
    bool isSignedVol;
    int maxOffset;
};

constexpr std::array<RegMeta, 32> kMatrixMeta = {{
    // Row 1: 1F801DC0h..CEh
    { PluginProcessor::reg_dAPF1,   "dAPF1",   "1DC0h", "APF1 delay time (0..743 ms @ 22.05 kHz; isolated lane unless WRAP GLT)", false, 0x0FFF },
    { PluginProcessor::reg_dAPF2,   "dAPF2",   "1DC2h", "APF2 delay time (0..743 ms @ 22.05 kHz; isolated lane unless WRAP GLT)", false, 0x0FFF },
    { PluginProcessor::reg_vIIR,    "vIIR",    "1DC4h", "Reflection low-pass / damping coefficient (-100%..+100%, neg. inverts)", true,  0 },
    { PluginProcessor::reg_vCOMB1,  "vCOMB1",  "1DC6h", "Early reflection comb tap 1 gain (-100%..+100%)",                        true,  0 },
    { PluginProcessor::reg_vCOMB2,  "vCOMB2",  "1DC8h", "Early reflection comb tap 2 gain (-100%..+100%)",                        true,  0 },
    { PluginProcessor::reg_vCOMB3,  "vCOMB3",  "1DCAh", "Early reflection comb tap 3 gain (-100%..+100%)",                        true,  0 },
    { PluginProcessor::reg_vCOMB4,  "vCOMB4",  "1DCCh", "Early reflection comb tap 4 gain (-100%..+100%)",                        true,  0 },
    { PluginProcessor::reg_vWALL,   "vWALL",   "1DCEh", "Wall feedback gain (safe cap +/-88%, +/-94% with Decay >100%)",          true,  0 },
    // Row 2: 1F801DD0h..DEh
    { PluginProcessor::reg_vAPF1,   "vAPF1",   "1DD0h", "Output allpass 1 feedback/diffusion gain (safe cap +/-84%; best on transients)", true, 0 },
    { PluginProcessor::reg_vAPF2,   "vAPF2",   "1DD2h", "Output allpass 2 feedback/diffusion gain (safe cap +/-84%; best on transients)", true, 0 },
    { PluginProcessor::reg_mLSAME,  "mLSAME",  "1DD4h", "Same-side reflection write offset L (8-byte units)",                     false, 0x3FFF },
    { PluginProcessor::reg_mRSAME,  "mRSAME",  "1DD6h", "Same-side reflection write offset R (8-byte units)",                     false, 0x3FFF },
    { PluginProcessor::reg_mLCOMB1, "mLCOMB1", "1DD8h", "Early comb tap 1 read offset L (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mRCOMB1, "mRCOMB1", "1DDAh", "Early comb tap 1 read offset R (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mLCOMB2, "mLCOMB2", "1DDCh", "Early comb tap 2 read offset L (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mRCOMB2, "mRCOMB2", "1DDEh", "Early comb tap 2 read offset R (8-byte units)",                          false, 0x3FFF },
    // Row 3: 1F801DE0h..EEh
    { PluginProcessor::reg_dLSAME,  "dLSAME",  "1DE0h", "Same-side reflection feedback tap L (8-byte units)",                     false, 0x3FFF },
    { PluginProcessor::reg_dRSAME,  "dRSAME",  "1DE2h", "Same-side reflection feedback tap R (8-byte units)",                     false, 0x3FFF },
    { PluginProcessor::reg_mLDIFF,  "mLDIFF",  "1DE4h", "Cross-side reflection write offset L (8-byte units)",                    false, 0x3FFF },
    { PluginProcessor::reg_mRDIFF,  "mRDIFF",  "1DE6h", "Cross-side reflection write offset R (8-byte units)",                    false, 0x3FFF },
    { PluginProcessor::reg_mLCOMB3, "mLCOMB3", "1DE8h", "Early comb tap 3 read offset L (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mRCOMB3, "mRCOMB3", "1DEAh", "Early comb tap 3 read offset R (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mLCOMB4, "mLCOMB4", "1DECh", "Early comb tap 4 read offset L (8-byte units)",                          false, 0x3FFF },
    { PluginProcessor::reg_mRCOMB4, "mRCOMB4", "1DEEh", "Early comb tap 4 read offset R (8-byte units)",                          false, 0x3FFF },
    // Row 4: 1F801DF0h..FEh
    { PluginProcessor::reg_dLDIFF,  "dLDIFF",  "1DF0h", "Cross-side reflection feedback tap L (8-byte units)",                    false, 0x3FFF },
    { PluginProcessor::reg_dRDIFF,  "dRDIFF",  "1DF2h", "Cross-side reflection feedback tap R (8-byte units)",                    false, 0x3FFF },
    { PluginProcessor::reg_mLAPF1,  "mLAPF1",  "1DF4h", "Shared-RAM APF1 address L (active only with WRAP GLT enabled)",          false, 0x3FFF },
    { PluginProcessor::reg_mRAPF1,  "mRAPF1",  "1DF6h", "Shared-RAM APF1 address R (active only with WRAP GLT enabled)",          false, 0x3FFF },
    { PluginProcessor::reg_mLAPF2,  "mLAPF2",  "1DF8h", "Shared-RAM APF2 address L (active only with WRAP GLT enabled)",          false, 0x3FFF },
    { PluginProcessor::reg_mRAPF2,  "mRAPF2",  "1DFAh", "Shared-RAM APF2 address R (active only with WRAP GLT enabled)",          false, 0x3FFF },
    { PluginProcessor::reg_vLIN,    "vLIN",    "1DFCh", "Reverb tank input gain L (-100%..+100%, neg. inverts)",                true,  0 },
    { PluginProcessor::reg_vRIN,    "vRIN",    "1DFEh", "Reverb tank input gain R (-100%..+100%, neg. inverts)",                true,  0 },
}};

// Order matches PluginProcessor::pRegs[0..34]: vLOUT, vROUT, mBASE, then regs[0..31].
constexpr std::array<const char*, 35> kRegIds = {{
    "vLOUT", "vROUT", "mBASE",
    "dAPF1", "dAPF2", "vIIR", "vCOMB1", "vCOMB2", "vCOMB3", "vCOMB4", "vWALL",
    "vAPF1", "vAPF2", "mLSAME", "mRSAME", "mLCOMB1", "mRCOMB1", "mLCOMB2", "mRCOMB2",
    "dLSAME", "dRSAME", "mLDIFF", "mRDIFF", "mLCOMB3", "mRCOMB3", "mLCOMB4", "mRCOMB4",
    "dLDIFF", "dRDIFF", "mLAPF1", "mRAPF1", "mLAPF2", "mRAPF2", "vLIN", "vRIN"
}};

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
    if (ms >= 1000.0)
        return juce::String(ms * 0.001, 2) + " s";
    if (ms >= 100.0)
        return juce::String(juce::roundToInt(ms)) + " ms";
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
        case 1: return a * t;                       // Attack
        case 2: return a + d * t;                   // Decay
        case 3: return a + d + s * 0.5f;            // Sustain
        case 4: return a + d + s + r * t;           // Release
        default: return -1.0f;
    }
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
    const double alpha = std::sin(w0) * 0.7071067811865475; // Q = 1/sqrt(2)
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
    buf[pos] = sanitize(s + g * y);
    if (++pos >= buf.size()) pos = 0;
    return y;
}

// =============================================================================
// PS1 SPU ADSR Envelope Follower (44.1 kHz, musical ms-calibrated PS1 curves)
// =============================================================================
double PluginProcessor::SpuEnv::step44k(bool trigger, bool retrigger, bool expMode,
                                        int atkIdx, int decIdx,
                                        int susLevelIdx, int relIdx) noexcept
{
    const double susTarget = juce::jlimit(0.0625, 1.0,
        static_cast<double>(juce::jlimit(0, 15, susLevelIdx) + 1) / 16.0);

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
        // Track sustain level smoothly while gate stays open.
        const double diff = susTarget - level;
        level += diff * 0.02;
        if (std::abs(diff) < 1e-4) level = susTarget;
        stagePos = 0.5;
        return level;
    }

    constexpr double kTickMs = 1000.0 / 44100.0;

    if (stage == EnvStage::Attack)
    {
        const double ms = envAtkMs(atkIdx);
        double rate = kTickMs / std::max(0.5, ms);
        // Authentic PS1 "fake exponential" attack slowdown above 75% (6000h / 8000h).
        if (expMode && level > 0.75)
            rate *= 0.25;
        level += rate;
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
        const double ms = envDecMs(decIdx);
        // PS1 Decay is always exponential toward sustain target.
        const double tauTicks = std::max(1.0, (ms * 0.30) / kTickMs);
        const double coef = 1.0 - std::exp(-1.0 / tauTicks);
        const double minStep = kTickMs / std::max(1.0, ms * 3.0);
        level += (susTarget - level) * coef - minStep * 0.25;
        const double span = std::max(0.01, 1.0 - susTarget);
        if (level <= susTarget + 0.001)
        {
            level = susTarget;
            stage = EnvStage::Sustain;
            stagePos = 0.5;
        }
        else
        {
            stagePos = juce::jlimit(0.0, 1.0, (1.0 - level) / span);
        }
        return level;
    }

    // Release
    const double ms = envRelMs(relIdx);
    if (expMode)
    {
        const double tauTicks = std::max(1.0, (ms * 0.32) / kTickMs);
        const double coef = 1.0 - std::exp(-1.0 / tauTicks);
        const double minStep = kTickMs / std::max(1.0, ms * 2.5);
        level -= level * coef + minStep * 0.15;
    }
    else
    {
        level -= kTickMs / std::max(0.5, ms);
    }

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
// Constructor & Parameter Registration (76 parameters, Hall default)
// =============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto reg = [&](Param idx, auto* ptr)
    {
        addParameter(ptr);
        allParams[idx] = ptr;
        return ptr;
    };

    auto pctRange = juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f);
    auto biRange = juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f);

    // Input / ADPCM / Pitch / Gaussian / PMON
    pAdpcmOn = reg(adpcmOn, new juce::AudioParameterBool(
        juce::ParameterID("adpcm_on", 1), "ADPCM Enable", false));
    pAdpcmAmt = reg(adpcmAmt, new juce::AudioParameterFloat(
        juce::ParameterID("adpcm_amt", 1), "ADPCM Amount", pctRange, 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pAdpcmShift = reg(adpcmShift, new juce::AudioParameterInt(
        juce::ParameterID("adpcm_shift", 1), "ADPCM Shift", 0, 13, 0,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return v == 0 ? "AUTO" : ("Shift " + juce::String(v - 1)); })));
    pAdpcmFilter = reg(adpcmFilter, new juce::AudioParameterChoice(
        juce::ParameterID("adpcm_filter", 1), "ADPCM Filter",
        juce::StringArray{ "AUTO", "F0", "F1", "F2", "F3", "F4" }, 0));
    pVxPitch = reg(vxPitch, new juce::AudioParameterInt(
        juce::ParameterID("vx_pitch", 1), "Pitch Shift", 0, 0x4000, 0x1000,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return formatVxPitch(v); })));
    pGaussOn = reg(gaussOn, new juce::AudioParameterBool(
        juce::ParameterID("gauss_on", 1), "Gaussian Interp", true));
    pPmonAmt = reg(pmonAmt, new juce::AudioParameterFloat(
        juce::ParameterID("pmon_amt", 1), "Pitch Mod Depth", pctRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pPmonGlitch = reg(pmonGlitch, new juce::AudioParameterBool(
        juce::ParameterID("pmon_glitch", 1), "PMON Sign Wrap", false));

    // Noise Generator (1F801D94h / SPUCNT)
    pNoiseShift = reg(noiseShift, new juce::AudioParameterInt(
        juce::ParameterID("noise_shift", 1), "Noise Clock Shift", 0, 15, 9,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [this](int v, int)
            {
                const int st = (pNoiseStep != nullptr) ? pNoiseStep->get() : 4;
                return "S" + juce::String(v) + " (~" + juce::String(juce::roundToInt(estimateNoiseHz(v, st))) + " Hz)";
            })));
    pNoiseStep = reg(noiseStep, new juce::AudioParameterInt(
        juce::ParameterID("noise_step", 1), "Noise Step", 4, 15, 4,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return juce::String(v) + "x"; })));
    pNoiseMix = reg(noiseMix, new juce::AudioParameterFloat(
        juce::ParameterID("noise_mix", 1), "Noise Mix", pctRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pNoiseFollow = reg(noiseFollow, new juce::AudioParameterFloat(
        juce::ParameterID("noise_follow", 1), "Noise Follow", pctRange, 0.5f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pNoiseToRev = reg(noiseToRev, new juce::AudioParameterBool(
        juce::ParameterID("noise_to_rev", 1), "Noise To Reverb", true));
    pNoiseExt = reg(noiseExt, new juce::AudioParameterBool(
        juce::ParameterID("noise_ext", 1), "Noise Ext Step", false));

    // Envelope / Sweep
    pEnvOn = reg(envOn, new juce::AudioParameterBool(
        juce::ParameterID("env_on", 1), "ADSR Enable", false));
    pEnvExp = reg(envExp, new juce::AudioParameterBool(
        juce::ParameterID("env_exp", 1), "ADSR Exp Mode", true));
    pEnvHold = reg(envHold, new juce::AudioParameterBool(
        juce::ParameterID("env_hold", 1), "ADSR Hold Gate", false));
    pEnvAtk = reg(envAtk, new juce::AudioParameterInt(
        juce::ParameterID("env_atk", 1), "Attack", 0, 31, 8,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return formatEnvMs(envAtkMs(v)); })));
    pEnvDec = reg(envDec, new juce::AudioParameterInt(
        juce::ParameterID("env_dec", 1), "Decay", 0, 15, 5,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return formatEnvMs(envDecMs(v)); })));
    pEnvSus = reg(envSus, new juce::AudioParameterInt(
        juce::ParameterID("env_sus", 1), "Sustain Level", 0, 15, 8,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return juce::String(juce::roundToInt(static_cast<double>(v + 1) * 100.0 / 16.0)) + "%"; })));
    pEnvRel = reg(envRel, new juce::AudioParameterInt(
        juce::ParameterID("env_rel", 1), "Release", 0, 31, 12,
        juce::AudioParameterIntAttributes().withStringFromValueFunction(
            [](int v, int) { return formatEnvMs(envRelMs(v)); })));
    pSweepAmt = reg(sweepAmt, new juce::AudioParameterFloat(
        juce::ParameterID("sweep_amt", 1), "Sweep Depth", biRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String::formatted("%+.0f%%", v * 100.0f); })));

    // Reverb Modes & Macros
    pRevClock = reg(revClock, new juce::AudioParameterChoice(
        juce::ParameterID("rev_clock", 1), "Reverb Sample Rate",
        juce::StringArray{ "22.05 kHz", "11.03 kHz", "Host Rate" }, 0));
    pRevBits = reg(revBits, new juce::AudioParameterChoice(
        juce::ParameterID("rev_bits", 1), "Reverb Bit Depth",
        juce::StringArray{ "16-bit PCM", "8-bit PCM", "32-bit Float" }, 0));
    pRevSize = reg(revSize, new juce::AudioParameterFloat(
        juce::ParameterID("rev_size", 1), "Reverb Size",
        juce::NormalisableRange<float>(0.10f, 8.00f, 0.01f, 0.50f), 1.00f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(v, 2) + "x"; })));
    pRevXfeed = reg(revXfeed, new juce::AudioParameterFloat(
        juce::ParameterID("rev_xfeed", 1), "Stereo Crossfeed", pctRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pRevSkew = reg(revSkew, new juce::AudioParameterFloat(
        juce::ParameterID("rev_skew", 1), "Stereo Tap Skew", biRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String::formatted("%+.0f%%", v * 100.0f); })));
    pRevFreeze = reg(revFreeze, new juce::AudioParameterBool(
        juce::ParameterID("rev_freeze", 1), "Reverb Freeze", false));
    pRevIirBug = reg(revIirBug, new juce::AudioParameterBool(
        juce::ParameterID("rev_iir_bug", 1), "vIIR -8000h Quirk", false));
    pRevWrapGlitch = reg(revWrapGlitch, new juce::AudioParameterBool(
        juce::ParameterID("rev_wrap_glitch", 1), "Shared-RAM Wrap Glitch", false));
    pMonoTv = reg(monoTv, new juce::AudioParameterBool(
        juce::ParameterID("mono_tv", 1), "Mono Folddown", false));
    pMix = reg(mix, new juce::AudioParameterFloat(
        juce::ParameterID("mix", 1), "Dry/Wet Mix", pctRange, 0.38f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pOutGain = reg(outGain, new juce::AudioParameterFloat(
        juce::ParameterID("out_gain", 1), "Output Gain",
        juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return formatGainDb(v); })));

    // General / Post-SPU Reverb Shaping Controls (neutral defaults preserve pure PS1 sound!)
    pRevPreDelay = reg(revPreDelay, new juce::AudioParameterFloat(
        juce::ParameterID("rev_pre_delay", 1), "Pre-Delay",
        juce::NormalisableRange<float>(0.0f, 250.0f, 0.1f, 0.65f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return v < 10.0f ? (juce::String(v, 1) + " ms") : (juce::String(juce::roundToInt(v)) + " ms"); })));
    pRevDecay = reg(revDecay, new juce::AudioParameterFloat(
        juce::ParameterID("rev_decay", 1), "Decay Scale",
        juce::NormalisableRange<float>(0.0f, 2.0f, 0.005f), 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pRevLowCut = reg(revLowCut, new juce::AudioParameterFloat(
        juce::ParameterID("rev_lowcut", 1), "Low-Cut Frequency",
        juce::NormalisableRange<float>(20.0f, 600.0f, 1.0f, 0.50f), 20.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return v <= 20.5f ? "OFF" : (juce::String(juce::roundToInt(v)) + " Hz"); })));
    pRevDamping = reg(revDamping, new juce::AudioParameterFloat(
        juce::ParameterID("rev_damping", 1), "Damping Frequency",
        juce::NormalisableRange<float>(800.0f, 20000.0f, 1.0f, 0.45f), 20000.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int)
            {
                if (v >= 19950.0f) return juce::String("OFF");
                return formatFreqHz(v);
            })));
    pRevWidth = reg(revWidth, new juce::AudioParameterFloat(
        juce::ParameterID("rev_width", 1), "Width",
        juce::NormalisableRange<float>(0.0f, 2.0f, 0.01f), 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pRevDiffusion = reg(revDiffusion, new juce::AudioParameterFloat(
        juce::ParameterID("rev_diffusion", 1), "Diffusion", pctRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));
    pRevModRate = reg(revModRate, new juce::AudioParameterFloat(
        juce::ParameterID("rev_mod_rate", 1), "Mod Rate",
        juce::NormalisableRange<float>(0.05f, 5.0f, 0.01f, 0.55f), 0.45f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(v, 2) + " Hz"; })));
    pRevModDepth = reg(revModDepth, new juce::AudioParameterFloat(
        juce::ParameterID("rev_mod_depth", 1), "Mod Depth", pctRange, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })));

    // All 35 Exact PS1 SPU Reverb Hardware Registers (default = Hall preset!)
    const auto& hall = psxspu::kReverbPresets[psxspu::kDefaultPresetIndex];

    auto makeSignedReg = [&](int regSlot, Param pIdx, const char* id, int defaultVal)
    {
        auto* p = new juce::AudioParameterInt(
            juce::ParameterID(id, 1), id, -32768, 32767, defaultVal,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [](int v, int) { return formatHex16(v) + " (" + formatSignedPct(v) + ")"; }));
        pRegs[static_cast<size_t>(regSlot)] = p;
        reg(pIdx, p);
    };

    auto makeOffsetReg = [&](int regSlot, Param pIdx, const char* id, int maxVal, int defaultVal)
    {
        auto fmtFn = [pIdx](int v, int)
        {
            if (pIdx == reg_dAPF1 || pIdx == reg_dAPF2) return formatApfDelay(v);
            if (pIdx == reg_mBASE) return formatMbase(v);
            return formatHex16(v);
        };
        auto* p = new juce::AudioParameterInt(
            juce::ParameterID(id, 1), id, 0, maxVal, defaultVal,
            juce::AudioParameterIntAttributes().withStringFromValueFunction(fmtFn));
        pRegs[static_cast<size_t>(regSlot)] = p;
        reg(pIdx, p);
    };

    makeSignedReg(0, reg_vLOUT, kRegIds[0], static_cast<int>(hall.safeOutVol));
    makeSignedReg(1, reg_vROUT, kRegIds[1], static_cast<int>(hall.safeOutVol));
    makeOffsetReg(2, reg_mBASE, kRegIds[2], 0xFFFF, static_cast<int>(hall.mBASE));

    for (size_t i = 0; i < 32; ++i)
    {
        const auto& meta = kMatrixMeta[i];
        const int slot = static_cast<int>(i) + 3;
        if (meta.isSignedVol)
            makeSignedReg(slot, meta.param, kRegIds[static_cast<size_t>(slot)],
                          static_cast<int>(psxspu::regSigned(hall.regs[i])));
        else
            makeOffsetReg(slot, meta.param, kRegIds[static_cast<size_t>(slot)],
                          meta.maxOffset, static_cast<int>(hall.regs[i]));
    }

    resetDspState();
}

void PluginProcessor::loadHardwarePreset(int index)
{
    if (index < 0 || index >= static_cast<int>(psxspu::kReverbPresets.size()))
        return;
    const auto& preset = psxspu::kReverbPresets[static_cast<size_t>(index)];

    auto setIntParam = [](juce::AudioParameterInt* p, int val)
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(p->getRange().getStart(), p->getRange().getEnd(), val)));
        p->endChangeGesture();
    };

    // Apply balanced per-preset output trims so Half Echo / Chaos Echo never spike louder than Hall.
    setIntParam(pRegs[0], static_cast<int>(preset.safeOutVol));
    setIntParam(pRegs[1], static_cast<int>(preset.safeOutVol));
    setIntParam(pRegs[2], static_cast<int>(preset.mBASE));
    for (size_t i = 0; i < 32; ++i)
    {
        const auto& meta = kMatrixMeta[i];
        const int v = meta.isSignedVol
            ? static_cast<int>(psxspu::regSigned(preset.regs[i]))
            : static_cast<int>(preset.regs[i]);
        setIntParam(pRegs[i + 3], v);
    }

    // Also zero the ring buffer safely on the audio thread like PS1 SDK init.
    requestClearReverbBuffer();
}

int PluginProcessor::detectHardwarePreset() const noexcept
{
    const int curMbase = pRegs[2]->get();
    for (size_t pi = 0; pi < psxspu::kReverbPresets.size(); ++pi)
    {
        const auto& preset = psxspu::kReverbPresets[pi];
        if (curMbase != static_cast<int>(preset.mBASE))
            continue;
        bool match = true;
        for (size_t i = 0; i < 32; ++i)
        {
            const int expected = kMatrixMeta[i].isSignedVol
                ? static_cast<int>(psxspu::regSigned(preset.regs[i]))
                : static_cast<int>(preset.regs[i]);
            if (pRegs[i + 3]->get() != expected)
            {
                match = false;
                break;
            }
        }
        if (match)
            return static_cast<int>(pi);
    }
    return -1;
}

void PluginProcessor::clearReverbBuffersNow() noexcept
{
    std::fill(revBuf.begin(), revBuf.end(), 0.0);
    for (auto& b : apfBuf) std::fill(b.begin(), b.end(), 0.0);
    revPos = 0;
    apfPos = 0;
    revPrevOutL = revPrevOutR = 0.0;
    revCurOutL = revCurOutR = 0.0;
    aaLpL = aaLpR = 0.0;
    wrapLpL = wrapLpR = 0.0;
    dcX1L = dcY1L = 0.0;
    dcX1R = dcY1R = 0.0;
    lenDipGain = 1.0;
    lenDipPhase = 1.0;
    lenDipActive = false;
    lastWrIdx.fill(SIZE_MAX);
    lastWrVal.fill(0.0);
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
    lastMbaseReg = -1;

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
    for (auto& p : pitchCh) p.reset();
    for (auto& pb : pitchBuf) std::fill(pb.begin(), pb.end(), 0.0);
    pitchWritePos = 0;
    grainPhase = { 0.0, 0.5 };
    smPitchRatio = 1.0;
    pmonEnv = 0.0;
    smFreezeBlend = 0.0;
    smNoiseToRev = 1.0;
    smSweepDepth = 0.0;
    spuEnv.reset();

    modPhase = 0.0;

    smoothInit = false;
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
    lastOffsetHash = 0;
    apRegs.fill(0);
    modeFadeState = 0;
    modePhase = 1.0;
    modeGain = 1.0;
    modeClearTank = false;
    apClockMode = 0;
    apBitMode = 0;
    apFreeze = false;
    apIirBug = false;
    apWrapGlitch = false;
    apGauss = true;
    apNoiseToRev = true;
    apPmonGlitch = false;
    curDapf = { 0x01A5, 0x0139 };
    tgtDapf = { 0x01A5, 0x0139 };
    apfXfadePos = { 0.0, 0.0 };
    apfXfadeActive = { false, false };

    fpdL = 1;
    fpdR = 1;
    uiPeakHoldSec = 0.0;
    vuBallistic = 0.0;
    vuLevel.store(0.0f, std::memory_order_relaxed);
    peakFlag.store(0.0f, std::memory_order_relaxed);
    envPlayhead.store(-1.0f, std::memory_order_relaxed);
    envStageUi.store(0, std::memory_order_relaxed);
    gateLit.store(false, std::memory_order_relaxed);
    clearRevRequest.store(false, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    revBuf.assign(kMaxReverbBufLen, 0.0);
    for (auto& b : apfBuf) b.assign(kMaxApfBufLen, 0.0);
    for (auto& pb : pitchBuf) pb.assign(kPitchBufLen, 0.0);

    const size_t maxPd = std::max<size_t>(64, static_cast<size_t>(std::ceil(0.260 * currentSampleRate)));
    preDelayBufL.assign(maxPd, 0.0);
    preDelayBufR.assign(maxPd, 0.0);

    const double srScale = currentSampleRate / 44100.0;
    constexpr std::array<int, 4> kDiffBaseL { 223, 349, 521, 787 };
    constexpr std::array<int, 4> kDiffBaseR { 251, 383, 563, 829 };
    for (size_t i = 0; i < 4; ++i)
    {
        diffL[i].allocate(static_cast<size_t>(std::llround(kDiffBaseL[i] * srScale)));
        diffR[i].allocate(static_cast<size_t>(std::llround(kDiffBaseR[i] * srScale)));
    }

    const size_t maxMod = std::max<size_t>(64, static_cast<size_t>(std::ceil(0.025 * currentSampleRate)));
    modBufL.assign(maxMod, 0.0);
    modBufR.assign(maxMod, 0.0);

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
                                  int shiftSel, int filterSel) noexcept
{
    const double dry = sanitize(inSample);
    const int32_t x16 = clamp16(static_cast<int32_t>(std::llround(dry * 32767.0)));
    const double absX = std::abs(static_cast<double>(x16));
    if (absX > ch.blockPeakAmp) ch.blockPeakAmp = absX;
    if (absX > ch.peakAmp) ch.peakAmp = absX;

    // Pick filter (auto every 28 samples from previous block residual, or user forced F0..F4).
    const int filtIdx = (filterSel <= 0) ? ch.autoFilter : juce::jlimit(0, 4, filterSel - 1);
    const auto& coeff = psxspu::kAdpcmFilters[static_cast<size_t>(filtIdx)];

    const int32_t pred = (coeff[0] * ch.s1 + coeff[1] * ch.s2 + 32) / 64;
    const int32_t res = x16 - pred;
    const double absRes = std::abs(static_cast<double>(res));
    if (absRes > ch.peakRes) ch.peakRes = absRes;

    // AUTO uses exact PS1 4-bit adaptive shift; manual CR 0..12 geometrically widens the
    // quantizer step from autoScale up to 0.65*peakAmp so every step adds crunch without muting.
    const int32_t autoScale = 1 << (12 - juce::jlimit(0, 12, ch.autoShift));
    double scale = static_cast<double>(autoScale);
    if (shiftSel > 0)
    {
        const double t = static_cast<double>(juce::jlimit(0, 12, shiftSel - 1)) / 12.0;
        const double maxSafeScale = std::max(static_cast<double>(autoScale), std::max(64.0, ch.peakAmp * 0.65));
        const double ratio = maxSafeScale / std::max(1.0, static_cast<double>(autoScale));
        scale = std::max(1.0, static_cast<double>(autoScale) * std::pow(ratio, t));
    }

    int32_t nibble = static_cast<int32_t>(std::llround(static_cast<double>(res) / scale));
    nibble = juce::jlimit(-8, 7, nibble);

    const int32_t recon = clamp16(static_cast<int32_t>(std::llround(static_cast<double>(nibble) * scale)) + pred);
    ch.s2 = ch.s1;
    ch.s1 = recon;

    // Track block stats for next 28-sample block auto shift/filter selection.
    ch.blockBuf[static_cast<size_t>(ch.blockPos)] = x16;
    if (++ch.blockPos >= 28)
    {
        // Choose finest shift that fits peak residual into 4-bit nibble range (-8..+7).
        int bestShift = 0;
        for (int s = 12; s >= 0; --s)
        {
            const double maxFit = static_cast<double>(7 * (1 << (12 - s)));
            if (ch.peakRes <= maxFit)
            {
                bestShift = s;
                break;
            }
        }
        ch.autoShift = bestShift;
        ch.peakAmp = std::max(64.0, std::max(ch.blockPeakAmp, ch.peakAmp * 0.72));
        ch.blockPeakAmp = 0.0;

        // Evaluate the 5 PS1 predictor filters on the finished block to pick lowest MSE.
        int bestFilt = 0;
        double bestErr = 1e30;
        const int32_t initS1 = ch.encS1;
        const int32_t initS2 = ch.encS2;
        for (int f = 0; f < 5; ++f)
        {
            const auto& fc = psxspu::kAdpcmFilters[static_cast<size_t>(f)];
            int32_t e1 = initS1;
            int32_t e2 = initS2;
            double err = 0.0;
            for (int i = 0; i < 28; ++i)
            {
                const int32_t pr = (fc[0] * e1 + fc[1] * e2 + 32) / 64;
                const double d = static_cast<double>(ch.blockBuf[static_cast<size_t>(i)] - pr);
                err += d * d;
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
// PS1 SPU 16-bit LFSR Noise Generator (exact PSXSPX 44.1 kHz algorithm)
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
    if (bitMode == 0) // Authentic 16-bit signed saturation (-32768..+32767)
    {
        const double q = std::round(s);
        return juce::jlimit(-32768.0, 32767.0, q);
    }
    if (bitMode == 1) // 8-bit crunchy lo-fi inside reverb RAM
    {
        const double q = std::round(s / 256.0) * 256.0;
        return juce::jlimit(-32768.0, 32767.0, q);
    }
    // FLOAT headroom mode: soft analog-style ceiling at +/-49152 so resonance can never explode.
    constexpr double kKnee = 32768.0;
    constexpr double kSpan = 16384.0;
    if (s > kKnee)  return kKnee + kSpan * std::tanh((s - kKnee) / kSpan);
    if (s < -kKnee) return -kKnee + kSpan * std::tanh((s + kKnee) / kSpan);
    return s;
}

// =============================================================================
// PS1 SPU Programmable Reverb Engine (all 35 registers + extensions)
// =============================================================================
void PluginProcessor::stepReverbTick(double inL, double inR,
                                     int clockMode, int bitMode,
                                     double sizeScale, double decayMacro, double xfeed, double skew,
                                     bool freeze, bool iirBug, bool wrapGlitch,
                                     double revRate,
                                     double dApf1F, double dApf2F,
                                     const std::array<double, 12>& vols,
                                     const std::array<int32_t, 35>& regs,
                                     double& outL, double& outR) noexcept
{
    if (revBuf.empty())
    {
        outL = outR = 0.0;
        return;
    }

    const int32_t mbaseReg = juce::jlimit(0, 0xFFFF, regs[2]);
    const uint32_t baseBytes = static_cast<uint32_t>(mbaseReg) * 8u;
    const uint32_t hwSizeBytes = (baseBytes < kSpuRamBytes) ? (kSpuRamBytes - baseBytes) : 8u;
    const double hwSamples = static_cast<double>(hwSizeBytes / 2u);

    const double rateScale = revRate / kRevRateBase;
    const double totalScale = sizeScale * rateScale;

    double targetLenF = std::max(8.0, hwSamples * totalScale);
    if (wrapGlitch)
        targetLenF = std::max(8.0, targetLenF * 0.63); // Safely simulate mBASE < 48000h wrap collision

    const size_t newLen = juce::jlimit<size_t>(8, revBuf.size(), static_cast<size_t>(std::llround(targetLenF)));
    if (newLen != revActiveLen)
    {
        if (revPos >= newLen)
        {
            // De-click buffer wrap when SIZE shrinks below the active write cursor
            revPos %= newLen;
            lenDipActive = true;
            lenDipPhase = 0.0;
            lenDipGain = 0.0;
        }
        revActiveLen = newLen;
    }
    if (lastMbaseReg != mbaseReg)
    {
        lastMbaseReg = mbaseReg;
        if (revPos >= revActiveLen) revPos = 0;
    }

    const bool apfIsExact = !apfXfadeActive[0] && !apfXfadeActive[1]
                         && (std::abs(dApf1F - static_cast<double>(regs[3])) < 1e-4)
                         && (std::abs(dApf2F - static_cast<double>(regs[4])) < 1e-4);
    const bool exactHwMode = (clockMode == 0 && std::abs(sizeScale - 1.0) < 1e-6 && std::abs(skew) < 1e-6 && apfIsExact);

    // Gently constrain stereo tap skew inside shared-RAM WRAP GLT mode so dragging
    // STEREO SKEW produces retro detune/glitches without violent colliding noise blasts.
    const double effSkew = wrapGlitch ? (skew * 0.25) : skew;

    auto mapOffF = [&](double regValF, double skewSide) noexcept -> double
    {
        if (exactHwMode)
            return static_cast<double>(static_cast<int64_t>(std::llround(regValF)) * 4);
        const double factor = std::max(0.15, 1.0 + effSkew * 0.18 * skewSide);
        return regValF * 4.0 * totalScale * factor;
    };

    const size_t len = revActiveLen;
    const int64_t cur = static_cast<int64_t>(revPos);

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
    const double writeGain = juce::jlimit(0.0, 1.0, 1.0 - smFreezeBlend);
    auto wr = [&](double offF, double val) noexcept
    {
        if (writeGain <= 1e-6) return;
        const size_t wi = wrapIndex(cur + (exactHwMode ? static_cast<int64_t>(offF) : static_cast<int64_t>(std::llround(offF))), len);
        const double q = quantizeBufSample(val, bitMode);
        if (writeGain >= 0.999999)
            revBuf[wi] = q;
        else
            revBuf[wi] += (q - revBuf[wi]) * writeGain;
    };
    // Gap-filling write for the 4 reflection lanes when SIZE/SKEW scales dynamically:
    // prevents moving write cursors from skipping samples and leaving jagged stale seams in revBuf.
    auto wrLane = [&](size_t lane, double offF, double val) noexcept
    {
        if (writeGain <= 1e-6) { lastWrIdx[lane] = SIZE_MAX; return; }
        const size_t wi = wrapIndex(cur + (exactHwMode ? static_cast<int64_t>(offF) : static_cast<int64_t>(std::llround(offF))), len);
        const double q = quantizeBufSample(val, bitMode);
        auto store = [&](size_t idx, double s) noexcept
        {
            if (writeGain >= 0.999999) revBuf[idx] = s;
            else revBuf[idx] += (s - revBuf[idx]) * writeGain;
        };
        if (!exactHwMode && !wrapGlitch && lastWrIdx[lane] < len)
        {
            const size_t prev = lastWrIdx[lane];
            const int64_t fwd = static_cast<int64_t>((wi + len - prev) % len);
            const int64_t bwd = static_cast<int64_t>((prev + len - wi) % len);
            if (fwd > 1 && fwd <= 16)
            {
                const double pv = lastWrVal[lane];
                for (int64_t k = 1; k < fwd; ++k)
                    store((prev + static_cast<size_t>(k)) % len, pv + (q - pv) * (static_cast<double>(k) / static_cast<double>(fwd)));
            }
            else if (bwd > 1 && bwd <= 16)
            {
                const double pv = lastWrVal[lane];
                for (int64_t k = 1; k < bwd; ++k)
                    store((prev + len - static_cast<size_t>(k)) % len, pv + (q - pv) * (static_cast<double>(k) / static_cast<double>(bwd)));
            }
        }
        store(wi, q);
        lastWrIdx[lane] = wi;
        lastWrVal[lane] = q;
    };

    // Smoothed signed 16-bit volume registers (-1.0 .. +1.0)
    // Order: vLOUT, vROUT, vIIR, vCOMB1..4, vWALL, vAPF1, vAPF2, vLIN, vRIN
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
            // Push toward long lush echo feedback while staying safely bounded (|vWALL| <= 0.94).
            const double push = juce::jlimit(0.0, 1.0, decayMacro - 1.0);
            const double baseSign = (regs[10] > 0) ? 1.0 : -1.0;
            const double targetAbs = std::abs(vWALL) + (0.94 - std::abs(vWALL)) * push;
            vWALL = baseSign * std::min(0.94, targetAbs);
        }
    }
    // Hearing-safety wall feedback clamp (prevents runaway screaming resonance in raw or WRAP GLT mode).
    const double wallLimit = wrapGlitch ? 0.72 : ((decayMacro > 1.01) ? 0.94 : 0.88);
    vWALL = juce::jlimit(-wallLimit, wallLimit, vWALL);
    // Keep isolated APF feedback strictly inside the unit circle (up to ±0.84 for clear transient
    // diffusion headroom above Hall's 0.75 default while ensuring Space Echo max APF decays cleanly);
    // cap colliding shared-RAM WRAP GLT feedback at ±0.68 to eliminate pink-noise blasts.
    const double apfLimit = wrapGlitch ? 0.68 : 0.84;
    const double vAPF1  = juce::jlimit(-apfLimit, apfLimit, vols[8]);
    const double vAPF2  = juce::jlimit(-apfLimit, apfLimit, vols[9]);
    const double vLIN   = vols[10];
    const double vRIN   = vols[11];

    // Rate-compensate 1-pole reflection damping outside authentic 22.05 kHz.
    if (clockMode != 0 && !iirBug && vIIR >= 0.0 && vIIR < 1.0)
    {
        const double pole = 1.0 - vIIR;
        vIIR = 1.0 - std::pow(std::max(0.0, pole), kRevRateBase / revRate);
    }

    // Displacements & memory addresses (relative to current buffer address).
    const double dAPF1   = mapOffF(dApf1F, 0.0);
    const double dAPF2   = mapOffF(dApf2F, 0.0);
    const double mLSAME  = mapOffF(static_cast<double>(regs[13]), -1.0);
    const double mRSAME  = mapOffF(static_cast<double>(regs[14]),  1.0);
    const double mLCOMB1 = mapOffF(static_cast<double>(regs[15]), -1.0);
    const double mRCOMB1 = mapOffF(static_cast<double>(regs[16]),  1.0);
    const double mLCOMB2 = mapOffF(static_cast<double>(regs[17]), -1.0);
    const double mRCOMB2 = mapOffF(static_cast<double>(regs[18]),  1.0);
    const double dLSAME  = mapOffF(static_cast<double>(regs[19]), -1.0);
    const double dRSAME  = mapOffF(static_cast<double>(regs[20]),  1.0);
    const double mLDIFF  = mapOffF(static_cast<double>(regs[21]), -1.0);
    const double mRDIFF  = mapOffF(static_cast<double>(regs[22]),  1.0);
    const double mLCOMB3 = mapOffF(static_cast<double>(regs[23]), -1.0);
    const double mRCOMB3 = mapOffF(static_cast<double>(regs[24]),  1.0);
    const double mLCOMB4 = mapOffF(static_cast<double>(regs[25]), -1.0);
    const double mRCOMB4 = mapOffF(static_cast<double>(regs[26]),  1.0);
    const double dLDIFF  = mapOffF(static_cast<double>(regs[27]), -1.0);
    const double dRDIFF  = mapOffF(static_cast<double>(regs[28]),  1.0);
    const double mLAPF1  = mapOffF(static_cast<double>(regs[29]), -1.0);
    const double mRAPF1  = mapOffF(static_cast<double>(regs[30]),  1.0);
    const double mLAPF2  = mapOffF(static_cast<double>(regs[31]), -1.0);
    const double mRAPF2  = mapOffF(static_cast<double>(regs[32]),  1.0);

    // Input scaling (integer 16-bit domain matches PSXSPX formulas directly).
    const double xf = juce::jlimit(0.0, 1.0, xfeed);
    const double dryL16 = sanitize(inL) * 32767.0;
    const double dryR16 = sanitize(inR) * 32767.0;
    const double lin = vLIN * (dryL16 * (1.0 - 0.5 * xf) + dryR16 * (0.5 * xf));
    const double rin = vRIN * (dryR16 * (1.0 - 0.5 * xf) + dryL16 * (0.5 * xf));

    const bool negateIirOut = iirBug && (regs[5] == -32768);
    auto softWrap16 = [](double x) noexcept -> double
    {
        constexpr double kKnee16 = 14000.0;
        return kKnee16 * std::tanh(sanitize(x) / kKnee16);
    };

    juce::ignoreUnused(freeze);
    if (writeGain > 1e-6)
    {
        // Same-side reflection IIR (L->L, R->R)
        const double lSamePrev = rd(mLSAME - 1);
        const double rSamePrev = rd(mRSAME - 1);
        double lSameVal = (lin + rd(dLSAME) * vWALL - lSamePrev) * vIIR + lSamePrev;
        double rSameVal = (rin + rd(dRSAME) * vWALL - rSamePrev) * vIIR + rSamePrev;
        if (negateIirOut) { lSameVal = -softWrap16(lSameVal) * 0.48; rSameVal = -softWrap16(rSameVal) * 0.48; }
        else if (wrapGlitch) { lSameVal = softWrap16(lSameVal); rSameVal = softWrap16(rSameVal); }
        wrLane(0, mLSAME, lSameVal);
        wrLane(1, mRSAME, rSameVal);

        // Diff-side cross-reflection IIR (R->L, L->R)
        const double lDiffPrev = rd(mLDIFF - 1);
        const double rDiffPrev = rd(mRDIFF - 1);
        double lDiffVal = (lin + rd(dRDIFF) * vWALL - lDiffPrev) * vIIR + lDiffPrev;
        double rDiffVal = (rin + rd(dLDIFF) * vWALL - rDiffPrev) * vIIR + rDiffPrev;
        if (negateIirOut) { lDiffVal = -softWrap16(lDiffVal) * 0.48; rDiffVal = -softWrap16(rDiffVal) * 0.48; }
        else if (wrapGlitch) { lDiffVal = softWrap16(lDiffVal); rDiffVal = softWrap16(rDiffVal); }
        wrLane(2, mLDIFF, lDiffVal);
        wrLane(3, mRDIFF, rDiffVal);
    }

    // Isolated Schroeder APF buffers prevent dAPF1/2 from colliding into adjacent lanes
    // (100% bit-exact for all 10 PSXSPX presets; WRAP GLT re-enables shared-buffer collisions).
    auto readPrivateApf = [&](size_t lane, double delaySamples) noexcept -> double
    {
        const auto& buf = apfBuf[lane];
        const size_t cap = buf.size();
        const double d = juce::jlimit(1.0, static_cast<double>(cap - 2), delaySamples);
        if (exactHwMode)
        {
            const size_t di = static_cast<size_t>(std::llround(d));
            return buf[(apfPos + cap - di) % cap];
        }
        const size_t i0 = static_cast<size_t>(std::floor(d));
        const double frac = d - static_cast<double>(i0);
        const size_t r0 = (apfPos + cap - i0) % cap;
        const size_t r1 = (r0 + cap - 1) % cap;
        return buf[r0] + (buf[r1] - buf[r0]) * frac;
    };

    const double dAPF1B = mapOffF(tgtDapf[0], 0.0);
    const double dAPF2B = mapOffF(tgtDapf[1], 0.0);
    auto smoothstep = [](double t) noexcept -> double {
        t = juce::jlimit(0.0, 1.0, t);
        return t * t * (3.0 - 2.0 * t);
    };
    const double apfMix1 = apfXfadeActive[0] ? smoothstep(apfXfadePos[0]) : 0.0;
    const double apfMix2 = apfXfadeActive[1] ? smoothstep(apfXfadePos[1]) : 0.0;

    auto readPrivateApfMix = [&](size_t lane, double dA, double dB, double xmix) noexcept -> double
    {
        const double a = (dA < 1.0) ? 0.0 : readPrivateApf(lane, dA);
        if (xmix <= 1e-6) return a;
        const double b = (dB < 1.0) ? 0.0 : readPrivateApf(lane, dB);
        return a + (b - a) * xmix;
    };

    auto runPrivateApf = [&](size_t lane, double x, double g, double dA, double dB, double xmix) noexcept -> double
    {
        if ((dA < 1.0 && dB < 1.0) || std::abs(g) < 1e-6)
        {
            apfBuf[lane][apfPos] = quantizeBufSample(x, bitMode);
            return x;
        }
        // Always keep isolated output allpasses running during FREEZE so the
        // frozen revBuf loop streams continuously without a 5.9s ring-buffer gap.
        const double delayed = readPrivateApfMix(lane, dA, dB, xmix);
        const double q = quantizeBufSample(x - g * delayed, bitMode);
        apfBuf[lane][apfPos] = q;
        return q * g + delayed;
    };

    const bool usePrivateApfs = !wrapGlitch && !apfBuf[0].empty();

    // 4-tap early echo comb filter (always runs continuously; freeze smoothly fades buffer writes to zero)
    double lOut = vCOMB1 * rd(mLCOMB1) + vCOMB2 * rd(mLCOMB2) + vCOMB3 * rd(mLCOMB3) + vCOMB4 * rd(mLCOMB4);
    double rOut = vCOMB1 * rd(mRCOMB1) + vCOMB2 * rd(mRCOMB2) + vCOMB3 * rd(mRCOMB3) + vCOMB4 * rd(mRCOMB4);

    if (usePrivateApfs)
    {
        lOut = runPrivateApf(0, lOut, vAPF1, dAPF1, dAPF1B, apfMix1);
        rOut = runPrivateApf(1, rOut, vAPF1, dAPF1, dAPF1B, apfMix1);
        lOut = runPrivateApf(2, lOut, vAPF2, dAPF2, dAPF2B, apfMix2);
        rOut = runPrivateApf(3, rOut, vAPF2, dAPF2, dAPF2B, apfMix2);
    }
    else
    {
        const double lApf1Del = rd(mLAPF1 - dAPF1);
        const double rApf1Del = rd(mRAPF1 - dAPF1);
        const double lApf1New = softWrap16(lOut - vAPF1 * lApf1Del);
        const double rApf1New = softWrap16(rOut - vAPF1 * rApf1Del);
        wr(mLAPF1, lApf1New);
        wr(mRAPF1, rApf1New);
        const double lApf1Q = writeGain <= 1e-6 ? rd(mLAPF1) : quantizeBufSample(lApf1New, bitMode);
        const double rApf1Q = writeGain <= 1e-6 ? rd(mRAPF1) : quantizeBufSample(rApf1New, bitMode);
        lOut = lApf1Q * vAPF1 + lApf1Del;
        rOut = rApf1Q * vAPF1 + rApf1Del;

        const double lApf2Del = rd(mLAPF2 - dAPF2);
        const double rApf2Del = rd(mRAPF2 - dAPF2);
        const double lApf2New = softWrap16(lOut - vAPF2 * lApf2Del);
        const double rApf2New = softWrap16(rOut - vAPF2 * rApf2Del);
        wr(mLAPF2, lApf2New);
        wr(mRAPF2, rApf2New);
        const double lApf2Q = writeGain <= 1e-6 ? rd(mLAPF2) : quantizeBufSample(lApf2New, bitMode);
        const double rApf2Q = writeGain <= 1e-6 ? rd(mRAPF2) : quantizeBufSample(rApf2New, bitMode);
        lOut = lApf2Q * vAPF2 + lApf2Del;
        rOut = rApf2Q * vAPF2 + rApf2Del;
    }

    // Wet output volume scaling (-1.0 .. +1.0) + soft safety damper on glitch/quirk modes
    double rawOutL = sanitize(lOut * vLOUT * kInv32k);
    double rawOutR = sanitize(rOut * vROUT * kInv32k);
    if (wrapGlitch || negateIirOut)
    {
        const double safetyCut = negateIirOut ? 2600.0 : 5200.0;
        const double lpC = 1.0 - std::exp(-kTwoPi * safetyCut / std::max(1000.0, revRate));
        wrapLpL += (rawOutL - wrapLpL) * lpC;
        wrapLpR += (rawOutR - wrapLpR) * lpC;
        const double trim = wrapGlitch ? 0.58 : 0.72;
        rawOutL = wrapLpL * trim;
        rawOutR = wrapLpR * trim;
    }
    if (lenDipActive)
    {
        lenDipPhase += 1.0 / std::max(1.0, 0.014 * revRate);
        if (lenDipPhase >= 1.0) { lenDipPhase = 1.0; lenDipGain = 1.0; lenDipActive = false; }
        else { lenDipGain = 0.5 * (1.0 - std::cos(3.14159265358979323846 * lenDipPhase)); }
        rawOutL *= lenDipGain;
        rawOutR *= lenDipGain;
    }
    outL = 0.96 * std::tanh(rawOutL / 0.96);
    outR = 0.96 * std::tanh(rawOutR / 0.96);

    if (++revPos >= len)
        revPos = 0;
    if (!apfBuf[0].empty() && ++apfPos >= apfBuf[0].size())
        apfPos = 0;
}

// =============================================================================
// Main Render Loop (float + double)
// =============================================================================
template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numIn = getTotalNumInputChannels();
    const int numOut = getTotalNumOutputChannels();
    if (numSamples <= 0 || numOut <= 0)
        return;

    for (int ch = numIn; ch < numOut; ++ch)
        buffer.clear(ch, 0, numSamples);

    const auto* inBus = getBus(true, 0);
    const auto* outBus = getBus(false, 0);
    if (inBus == nullptr || outBus == nullptr || !inBus->isEnabled() || !outBus->isEnabled())
        return;

    const double sr = currentSampleRate > 0.0 ? currentSampleRate : 44100.0;
    const double invN = 1.0 / static_cast<double>(numSamples);

    // Snapshot parameters for the block
    const bool adpcmEnabled = pAdpcmOn->get();
    const double tAdpcmAmt = adpcmEnabled ? static_cast<double>(pAdpcmAmt->get()) : 0.0;
    const int adpcmShiftSel = pAdpcmShift->get();
    const int adpcmFilterSel = pAdpcmFilter->getIndex();

    const int32_t rawVxPitch = pVxPitch->get();
    const bool reqGauss = pGaussOn->get();
    const double tPmonAmt = static_cast<double>(pPmonAmt->get());
    const bool reqPmonGlitch = pPmonGlitch->get();

    const int nShift = pNoiseShift->get();
    const int nStepRaw = pNoiseStep->get();
    const bool nExt = pNoiseExt->get();
    const int nStep = nExt ? juce::jlimit(4, 15, nStepRaw) : juce::jlimit(4, 7, nStepRaw);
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
    const double sweepDepth = static_cast<double>(pSweepAmt->get());

    const int reqClockMode = pRevClock->getIndex(); // 0=22.05k, 1=11.0k, 2=FULL
    const int reqBitMode = pRevBits->getIndex();    // 0=16-BIT, 1=8-BIT, 2=FLOAT
    const double sizeScale = static_cast<double>(pRevSize->get());
    const double decayMacro = static_cast<double>(pRevDecay->get());
    const double xfeed = static_cast<double>(pRevXfeed->get());
    const double skew = static_cast<double>(pRevSkew->get());
    const bool reqFreeze = pRevFreeze->get();
    const bool reqIirBug = pRevIirBug->get();
    const bool reqWrapGlitch = pRevWrapGlitch->get();
    const bool monoOn = pMonoTv->get();
    const double tMix = static_cast<double>(pMix->get());
    const double tOutGain = static_cast<double>(pOutGain->get());

    const double tPreDelayMs = static_cast<double>(pRevPreDelay->get());
    const double lowCutHz = static_cast<double>(pRevLowCut->get());
    const double dampingHz = static_cast<double>(pRevDamping->get());
    const double tWidth = static_cast<double>(pRevWidth->get());
    const double tDiffusion = static_cast<double>(pRevDiffusion->get());
    const double modRateHz = static_cast<double>(pRevModRate->get());
    const double tModDepth = static_cast<double>(pRevModDepth->get());

    const bool lowCutOn = lowCutHz > 20.5;
    const bool dampOn = dampingHz < 19950.0;
    if (lowCutOn)
    {
        lowCutL.setHighPass(lowCutHz, sr);
        lowCutR.setHighPass(lowCutHz, sr);
    }
    if (dampOn)
    {
        dampL.setLowPass(dampingHz, sr);
        dampR.setLowPass(dampingHz, sr);
    }

    std::array<int32_t, 35> regs {};
    for (size_t i = 0; i < 35; ++i)
        regs[i] = pRegs[i]->get();

    constexpr double kInv32k = 1.0 / 32768.0;
    const std::array<double, 12> targetVols {
        static_cast<double>(regs[0])  * kInv32k, // vLOUT
        static_cast<double>(regs[1])  * kInv32k, // vROUT
        static_cast<double>(regs[5])  * kInv32k, // vIIR
        static_cast<double>(regs[6])  * kInv32k, // vCOMB1
        static_cast<double>(regs[7])  * kInv32k, // vCOMB2
        static_cast<double>(regs[8])  * kInv32k, // vCOMB3
        static_cast<double>(regs[9])  * kInv32k, // vCOMB4
        static_cast<double>(regs[10]) * kInv32k, // vWALL
        static_cast<double>(regs[11]) * kInv32k, // vAPF1
        static_cast<double>(regs[12]) * kInv32k, // vAPF2
        static_cast<double>(regs[33]) * kInv32k, // vLIN
        static_cast<double>(regs[34]) * kInv32k  // vRIN
    };
    const double tDapf1 = static_cast<double>(regs[3]);
    const double tDapf2 = static_cast<double>(regs[4]);

    // Click-free preset / CLR RAM request: if tank is silent clear immediately; else cosine fade out -> clear -> optional hold -> cosine fade in.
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
            apRegs = regs;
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

    // Click-free discrete mode-switch & integer offset-register cosine S-curve crossfade.
    // Note: FREEZE, TO REV ONLY, and bit-depth (16b/8b/FLT) switch continuously without wiping the tank.
    const uint32_t modeHash = (static_cast<uint32_t>(reqClockMode) & 0x3u)
                            | (reqIirBug ? (1u << 5) : 0u)
                            | (reqWrapGlitch ? (1u << 6) : 0u)
                            | (reqGauss ? (1u << 7) : 0u)
                            | (reqPmonGlitch ? (1u << 9) : 0u);

    uint64_t offsetHash = 14695981039346656037ULL;
    auto fnvMix = [&](int32_t v) noexcept {
        offsetHash ^= static_cast<uint64_t>(static_cast<uint32_t>(v));
        offsetHash *= 1099511628211ULL;
    };
    fnvMix(regs[2]); // mBASE
    for (size_t ri = 13; ri <= 32; ++ri)
        fnvMix(regs[ri]);

    const bool needTankClear = (reqClockMode != apClockMode)
                            || (reqWrapGlitch != apWrapGlitch)
                            || (offsetHash != lastOffsetHash);

    auto applyRequestedModes = [&]() noexcept
    {
        apClockMode = reqClockMode;
        apBitMode = reqBitMode;
        apFreeze = reqFreeze;
        apIirBug = reqIirBug;
        apWrapGlitch = reqWrapGlitch;
        apGauss = reqGauss;
        apNoiseToRev = reqNToRev;
        apPmonGlitch = reqPmonGlitch;
        apRegs = regs;
        lastModeHash = modeHash;
        lastOffsetHash = offsetHash;
    };

    // Bit-depth updates immediately (no tank wipe, zero dropouts under rapid automation!).
    apBitMode = reqBitMode;

    // Never interrupt an active fade-out/fade-in even if lastWetEnv was reset during tank clear.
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
    else if (clearState == 0 && (modeHash != lastModeHash || offsetHash != lastOffsetHash) && modeFadeState == 0)
    {
        modeClearTank = needTankClear;
        modeFadeState = 1;
        modePhase = 0.0;
    }

    // Update RAM telemetry atomics for the editor map.
    const uint32_t mbaseRegU = static_cast<uint32_t>(juce::jlimit(0, 0xFFFF, regs[2]));
    const uint32_t baseBytes = mbaseRegU * 8u;
    const uint32_t hwSizeBytes = (baseBytes < kSpuRamBytes) ? (kSpuRamBytes - baseBytes) : 8u;
    const uint32_t scaledBytes = static_cast<uint32_t>(std::min<double>(
        static_cast<double>(kMaxReverbBufLen * 2u),
        std::llround(static_cast<double>(hwSizeBytes) * sizeScale)));
    revBytesUi.store(scaledBytes, std::memory_order_relaxed);
    revOverflowUi.store(scaledBytes > (kSpuRamBytes - 0x1000u), std::memory_order_relaxed);
    mbaseUi.store(static_cast<uint16_t>(mbaseRegU), std::memory_order_relaxed);

    if (!smoothInit)
    {
        smMix = tMix;
        smOutGain = tOutGain;
        smAdpcmAmt = tAdpcmAmt;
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
        apRegs = regs;
        smWidth = tWidth;
        smDiffusion = tDiffusion;
        smModDepth = tModDepth;
        smMonoBlend = monoOn ? 1.0 : 0.0;
        smEnvBlend = envEnabled ? 1.0 : 0.0;
        smLowCutBlend = lowCutOn ? 1.0 : 0.0;
        smDampBlend = dampOn ? 1.0 : 0.0;
        smPitchRatio = vxPitchToRatio(rawVxPitch);
        smFreezeBlend = reqFreeze ? 1.0 : 0.0;
        smNoiseToRev = reqNToRev ? 1.0 : 0.0;
        smSweepDepth = sweepDepth;
        smRegsVol = targetVols;
        smoothInit = true;
    }

    const double tPitchRatio = vxPitchToRatio(rawVxPitch);
    const double tFreezeBlend = reqFreeze ? 1.0 : 0.0;
    const double tNoiseToRev = reqNToRev ? 1.0 : 0.0;
    const double dMix = (tMix - smMix) * invN;
    const double dGain = (tOutGain - smOutGain) * invN;
    const double dAdpcm = (tAdpcmAmt - smAdpcmAmt) * invN;
    const double dNoise = (tNoiseMix - smNoiseMix) * invN;
    const double dPmon = (tPmonAmt - smPmonAmt) * invN;
    const double dPd = (tPreDelayMs - smPreDelayMs) * invN;
    const double dWidth = (tWidth - smWidth) * invN;
    const double dDiff = (tDiffusion - smDiffusion) * invN;
    const double dMod = (tModDepth - smModDepth) * invN;
    const double regCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    const double apfCoef = 1.0 - std::exp(-1.0 / (0.045 * sr));
    const double sizeCoef = 1.0 - std::exp(-1.0 / (0.110 * sr));
    const double maxSizeStep = 1.40 / sr; // Gentle tape-varispeed slew cap eliminates 12 kHz Doppler chirp on Delay!
    const double blendCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    const double freezeCoef = 1.0 - std::exp(-1.0 / (0.025 * sr));
    const double pitchCoef = 1.0 - std::exp(-1.0 / (0.015 * sr));
    const double clearDownStep = 1.0 / std::max(1.0, 0.018 * sr);
    const double clearUpStep = 1.0 / std::max(1.0, 0.025 * sr);
    const double modeDownStep = 1.0 / std::max(1.0, 0.018 * sr);
    const double modeUpStep = 1.0 / std::max(1.0, 0.025 * sr);
    const double apfXfadeStep = 1.0 / std::max(1.0, 0.022 * sr);
    constexpr double kPi = 3.14159265358979323846;
    const double dcR = juce::jlimit(0.95, 0.9998, 1.0 - (kTwoPi * 8.0 / sr));
    const double tMonoBlend = monoOn ? 1.0 : 0.0;
    const double tEnvBlend = envEnabled ? 1.0 : 0.0;
    const double tLowCutBlend = lowCutOn ? 1.0 : 0.0;
    const double tDampBlend = dampOn ? 1.0 : 0.0;

    const bool stereo = numOut >= 2;
    T* outDataL = buffer.getWritePointer(0);
    T* outDataR = stereo ? buffer.getWritePointer(1) : nullptr;
    const T* inDataL = numIn >= 1 ? buffer.getReadPointer(0) : nullptr;
    const T* inDataR = numIn >= 2 ? buffer.getReadPointer(1) : inDataL;

    const double spuInc = kSpuRate / sr;
    const double followAtk = 1.0 - std::exp(-1.0 / (0.004 * sr));
    const double followRel = 1.0 - std::exp(-1.0 / (0.085 * sr));
    const double slowAtk = 1.0 - std::exp(-1.0 / (0.045 * sr));
    const double slowRel = 1.0 - std::exp(-1.0 / (0.220 * sr));
    const int retrigCoolSamples = std::max(1, static_cast<int>(std::llround(0.110 * sr)));

    double blockPeak = 0.0;
    double preLimitPeak = 0.0;
    double blockSumSq = 0.0;
    double lastEnvVal = envEnabled ? spuEnv.level : 1.0;

    for (int n = 0; n < numSamples; ++n)
    {
        // Advance click-free cosine S-curve tank clear & discrete mode crossfade envelopes
        if (clearState == 1)
        {
            clearPhase += clearDownStep;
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
            clearHoldRemaining -= 1.0 / sr;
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
            clearPhase += clearUpStep;
            if (clearPhase >= 1.0) { clearPhase = 1.0; clearGain = 1.0; clearHoldTarget = 0.0; clearState = 0; }
            else { clearGain = 0.5 * (1.0 - std::cos(kPi * clearPhase)); }
        }

        if (modeFadeState == 1)
        {
            modePhase += modeDownStep;
            if (modePhase >= 1.0)
            {
                modePhase = 0.0;
                modeGain = 0.0;
                if (modeClearTank)
                    clearReverbBuffersNow();
                applyRequestedModes();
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
            modePhase += modeUpStep;
            if (modePhase >= 1.0) { modePhase = 1.0; modeGain = 1.0; modeFadeState = 0; }
            else { modeGain = 0.5 * (1.0 - std::cos(kPi * modePhase)); }
        }

        const int clockMode = apClockMode;
        const int bitMode = apBitMode;
        const bool freezeOn = reqFreeze;
        const bool iirBugOn = apIirBug;
        const bool wrapGlitchOn = apWrapGlitch;
        const bool gaussEnabled = apGauss;
        const bool pmonGlitchOn = apPmonGlitch;

        const double revRate = (clockMode == 0) ? 22050.0
                             : (clockMode == 1) ? 11025.0
                                                : sr;
        const double revInc = revRate / sr;
        const double aaCutoff = (clockMode == 2) ? (0.45 * sr) : std::min(0.42 * revRate, 0.45 * sr);
        const double aaCoef = 1.0 - std::exp(-kTwoPi * aaCutoff / sr);

        smMix += dMix;
        smOutGain += dGain;
        smAdpcmAmt += dAdpcm;
        smNoiseMix += dNoise;
        smPmonAmt += dPmon;
        smPreDelayMs += dPd;
        if (clearState != 1)
        {
            const double rawSizeDelta = (sizeScale - smSizeScale) * sizeCoef;
        smSizeScale += juce::jlimit(-maxSizeStep, maxSizeStep, rawSizeDelta);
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

            // Advance zero-Doppler dual-tap crossfade for private APF delays (dAPF1/dAPF2)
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
        smNoiseToRev += (tNoiseToRev - smNoiseToRev) * blendCoef;
        if (std::abs(tNoiseToRev - smNoiseToRev) < 1e-4) smNoiseToRev = tNoiseToRev;
        smSweepDepth += (sweepDepth - smSweepDepth) * blendCoef;
        smPitchRatio += (tPitchRatio - smPitchRatio) * pitchCoef;
        if (std::abs(tPitchRatio - smPitchRatio) < 1e-4) smPitchRatio = tPitchRatio;

        double inL = inDataL ? sanitize(static_cast<double>(inDataL[n])) : 0.0;
        double inR = inDataR ? sanitize(static_cast<double>(inDataR[n])) : inL;

        // Input envelope followers (for Noise Follow + ADSR gate & transient re-trigger)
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

        // 1) Optional SPU-ADPCM block crunch
        if (smAdpcmAmt > 1e-5)
        {
            inL = stepAdpcm(adpcm[0], inL, smAdpcmAmt, adpcmShiftSel, adpcmFilterSel);
            inR = stepAdpcm(adpcm[1], inR, smAdpcmAmt, adpcmShiftSel, adpcmFilterSel);
        }

        // 2) Advance 44.1 kHz SPU sub-clock (Noise LFSR + ADSR)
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
                envGain = spuEnv.step44k(trig, doRetrig, envExpMode, envAtkShift, envDecShift, envSusIdx, envRelShift);
                lastEnvVal = envGain;
            }
        }

        // 3) Real dual-grain Hann-windowed pitch shifter (VxPITCH + PS1 4-pt Gaussian + PMON + SIGN! glitch)
        double dryL = inL;
        double dryR = inR;
        const bool pitchBypass = (std::abs(smPitchRatio - 1.0) < 1e-4) && (smPmonAmt < 1e-4) && !gaussEnabled;

        if (!pitchBuf[0].empty())
        {
            const size_t pCap = pitchBuf[0].size();
            pitchBuf[0][pitchWritePos] = inL;
            pitchBuf[1][pitchWritePos] = inR;

            const double grainLen = juce::jlimit(256.0, 2800.0, 0.045 * sr);

            // Envelope-normalized cross-channel modulator so PMON works cleanly at any level
            const double normFloor = std::max(0.08, pmonEnv);
            double modL = juce::jlimit(-1.0, 1.0, inR / normFloor);
            double modR = juce::jlimit(-1.0, 1.0, inL / normFloor);
            if (smNoiseMix > 0.01)
            {
                modL = juce::jlimit(-1.0, 1.0, modL * 0.72 + lastNoise * 0.55);
                modR = juce::jlimit(-1.0, 1.0, modR * 0.72 + lastNoise * 0.55);
            }
            if (pmonGlitchOn)
            {
                // Authentic 16-bit signed wraparound fold on modulation depth (SIGN! glitch)
                const int16_t wL = static_cast<int16_t>(static_cast<int32_t>(std::llround(modL * 32767.0 * 2.4)));
                const int16_t wR = static_cast<int16_t>(static_cast<int32_t>(std::llround(modR * 32767.0 * 2.4)));
                modL = static_cast<double>(wL) / 32768.0;
                modR = static_cast<double>(wR) / 32768.0;
            }

            const double avgMod = 0.5 * (modL + modR);
            const double instRatio = juce::jlimit(0.20, 4.0, smPitchRatio * (1.0 + avgMod * smPmonAmt * 0.70));
            const double phaseDelta = (1.0 - instRatio) / grainLen;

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
                    constexpr double kInvG = 1.0 / 32768.0;
                    // As frac increases 0->1 (delay moves older i0 -> i0+1), peak weight 0x59B3 moves s2 -> s1.
                    return (static_cast<double>(psxspu::kGaussTable[0x000 + gi]) * s0
                          + static_cast<double>(psxspu::kGaussTable[0x100 + gi]) * s1
                          + static_cast<double>(psxspu::kGaussTable[0x1FF - gi]) * s2
                          + static_cast<double>(psxspu::kGaussTable[0x0FF - gi]) * s3) * kInvG;
                }
                const double s0 = buf[(pitchWritePos + pCap - i0) % pCap];
                const double s1 = buf[(pitchWritePos + pCap - (i0 + 1)) % pCap];
                return s0 + (s1 - s0) * frac;
            };

            // Advance dual offset grains (Hann windows sum identically to 1.0 everywhere)
            for (size_t g = 0; g < 2; ++g)
            {
                grainPhase[g] += phaseDelta;
                while (grainPhase[g] >= 1.0) grainPhase[g] -= 1.0;
                while (grainPhase[g] < 0.0)  grainPhase[g] += 1.0;
            }

            if (!pitchBypass)
            {
                const bool onlyGauss = (std::abs(smPitchRatio - 1.0) < 1e-4) && (smPmonAmt < 1e-4) && gaussEnabled;
                if (onlyGauss)
                {
                    // Gentle authentic PS1 Gaussian reconstruction filter with minimal latency
                    dryL = readPitchSample(0, 4.5);
                    dryR = readPitchSample(1, 4.5);
                }
                else
                {
                    double accL = 0.0, accR = 0.0;
                    for (size_t g = 0; g < 2; ++g)
                    {
                        const double p = grainPhase[g];
                        const double w = 0.5 * (1.0 - std::cos(kTwoPi * p));
                        const double d = 4.0 + p * grainLen;
                        accL += readPitchSample(0, d) * w;
                        accR += readPitchSample(1, d) * w;
                    }
                    dryL = accL;
                    dryR = accR;
                }
            }

            if (++pitchWritePos >= pCap) pitchWritePos = 0;
        }

        // 4) Noise injection (musical envelope-following + ear-safe tapered level + smooth TO REV crossfade)
        const double envFollowNorm = juce::jlimit(0.0, 1.0, std::pow(followEnv * 2.2, 1.4));
        const double followGain = (1.0 - nFollow) + nFollow * envFollowNorm;
        const double noiseTaper = std::pow(juce::jlimit(0.0, 1.0, smNoiseMix), 1.3) * 0.22;
        const double noiseSig = lastNoise * noiseTaper * followGain;
        const double noiseDry = noiseSig * (1.0 - smNoiseToRev);
        const double noiseRev = noiseSig * smNoiseToRev;
        dryL += noiseDry;
        dryR += noiseDry;

        // 5) ADSR volume shaping
        if (envEnabled || smEnvBlend > 1e-4)
        {
            const double eg = envEnabled ? envGain : 1.0;
            dryL *= 1.0 + (eg - 1.0) * smEnvBlend;
            dryR *= 1.0 + (eg - 1.0) * smEnvBlend;
        }

        // 6) Pre-Delay (0..250 ms) + Reverb feed (with anti-alias filter when downsampling)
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

        // Ramp tank feed alongside output fade so cleared tanks never launch a sharp wavefront.
        const double tankFade = clearGain * modeGain;
        revFeedL *= tankFade;
        revFeedR *= tankFade;

        double wetL = 0.0;
        double wetR = 0.0;
        const double activeDapf1 = wrapGlitchOn ? smDapf1 : curDapf[0];
        const double activeDapf2 = wrapGlitchOn ? smDapf2 : curDapf[1];
        if (clockMode == 2) // Full host rate (bright mode)
        {
            stepReverbTick(revFeedL, revFeedR, clockMode, bitMode,
                           smSizeScale, smDecayMacro, smXfeed, smSkew,
                           freezeOn, iirBugOn, wrapGlitchOn,
                           revRate, activeDapf1, activeDapf2, smRegsVol, apRegs, wetL, wetR);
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
                stepReverbTick(aaLpL, aaLpR, clockMode, bitMode,
                               smSizeScale, smDecayMacro, smXfeed, smSkew,
                               freezeOn, iirBugOn, wrapGlitchOn,
                               revRate, activeDapf1, activeDapf2, smRegsVol, apRegs, revCurOutL, revCurOutR);
            }

            // Smooth linear interpolation between 22.05k / 11.0k reverb ticks
            wetL = revPrevOutL + (revCurOutL - revPrevOutL) * revPhase;
            wetR = revPrevOutR + (revCurOutR - revPrevOutR) * revPhase;
        }

        // Gentle ~8 Hz post-tank DC blocker (protects against vIIR=-8000h DC accumulation).
        {
            const double dOutL = wetL - dcX1L + dcR * dcY1L;
            const double dOutR = wetR - dcX1R + dcR * dcY1R;
            dcX1L = wetL; dcY1L = sanitize(dOutL);
            dcX1R = wetR; dcY1R = sanitize(dOutR);
            wetL = dcY1L;
            wetR = dcY1R;
        }

        // Apply click-free preset clear & discrete mode crossfade ramps to wet tank output.
        wetL *= tankFade;
        wetR *= tankFade;

        // Track active wet level so clears/switches on an already-silent buffer happen instantaneously.
        const double absWet = std::max(std::abs(wetL), std::abs(wetR));
        lastWetEnv = absWet > lastWetEnv ? absWet : (lastWetEnv * 0.9995);

        // 6b) Post-SPU Wet Reverb Shaping (strictly outside pure PS1 hardware loop)
        //   (1) 4-stage stereo Schroeder Allpass Diffuser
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

        //   (2) Stereo quadrature-sine chorus modulation
        if (!modBufL.empty() && smModDepth > 1e-4)
        {
            const size_t mLen = modBufL.size();
            modBufL[modPos] = wetL;
            modBufR[modPos] = wetR;

            modPhase += modRateHz / sr;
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

            const double mL = readMod(modBufL, center + std::sin(ang) * swing);
            const double mR = readMod(modBufR, center + std::cos(ang) * swing);
            const double blend = std::min(1.0, smModDepth * 1.35);
            wetL += (mL - wetL) * blend;
            wetR += (mR - wetR) * blend;

            if (++modPos >= mLen) modPos = 0;
        }

        //   (3) Post-reverb Low-Cut (Butterworth HPF) & Damping (Butterworth LPF) with click-free crossfade
        if (smLowCutBlend > 1e-4)
        {
            const double hpL = lowCutL.process(wetL);
            const double hpR = lowCutR.process(wetR);
            wetL += (hpL - wetL) * smLowCutBlend;
            wetR += (hpR - wetR) * smLowCutBlend;
        }
        if (smDampBlend > 1e-4)
        {
            const double lpL = dampL.process(wetL);
            const double lpR = dampR.process(wetR);
            wetL += (lpL - wetL) * smDampBlend;
            wetR += (lpR - wetR) * smDampBlend;
        }

        //   (4) Post-reverb Mid/Side Stereo Width (0% mono .. 100% authentic .. 200% wide)
        if (std::abs(smWidth - 1.0) > 1e-4)
        {
            const double mid = 0.5 * (wetL + wetR);
            const double side = 0.5 * (wetL - wetR) * smWidth;
            wetL = mid + side;
            wetR = mid - side;
        }

        // 7) Mix + Output gain + Sweep Pan/Phase (both dry & wet!) + Mono TV folddown
        double outL = (dryL * (1.0 - smMix) + wetL * smMix) * smOutGain;
        double outR = (dryR * (1.0 - smMix) + wetR * smMix) * smOutGain;

        if (std::abs(smSweepDepth) > 1e-4)
        {
            const double effSweepHz = 0.15 + std::abs(smSweepDepth) * 3.05;
            sweepPhase += effSweepHz / sr;
            if (sweepPhase >= 1.0) sweepPhase -= std::floor(sweepPhase);
            const double lfo = std::sin(kTwoPi * sweepPhase);
            if (smSweepDepth > 0.0)
            {
                // Smooth equal-power stereo auto-pan sweep (0% = center, +100% = full L<->R pan)
                const double depth = juce::jlimit(0.0, 1.0, smSweepDepth);
                const double pan = 0.5 + 0.5 * depth * lfo; // 0..1
                const double gL = std::cos(pan * (kPi * 0.5)) * 1.41421356237;
                const double gR = std::sin(pan * (kPi * 0.5)) * 1.41421356237;
                outL *= 1.0 + (gL - 1.0) * depth;
                outR *= 1.0 + (gR - 1.0) * depth;
            }
            else
            {
                // Authentic PS1 negative-volume stereo phase sweep: R sweeps smoothly +1 <-> -1!
                const double depth = juce::jlimit(0.0, 1.0, -smSweepDepth);
                const double gL = 1.0 - 0.35 * depth * (0.5 - 0.5 * lfo);
                const double gR = 1.0 - depth * (1.0 - lfo); // at depth=1: sweeps +1 -> 0 -> -1!
                outL *= gL;
                outR *= gR;
            }
        }

        if (smMonoBlend > 1e-4)
        {
            const double m = 0.5 * (outL + outR);
            outL += (m - outL) * smMonoBlend;
            outR += (m - outR) * smMonoBlend;
        }

        outL = sanitize(outL);
        outR = sanitize(outR);

        // Stereo-linked hearing-protection soft limiter + brickwall ceiling (-0.45 dBFS).
        // Linear and bit-clean below 0.70 (-3.1 dBFS); mathematically cannot exceed +/-0.95.
        constexpr double kKnee = 0.70;
        constexpr double kCeiling = 0.944; // -0.50 dBFS
        constexpr double kSpan = kCeiling - kKnee;
        const double linkPk = std::max(std::abs(outL), std::abs(outR));
        if (linkPk > preLimitPeak) preLimitPeak = linkPk;
        if (linkPk > kKnee)
        {
            const double safePk = kKnee + kSpan * std::tanh((linkPk - kKnee) / kSpan);
            const double atten = safePk / linkPk;
            outL *= atten;
            outR *= atten;
        }

        outL = juce::jlimit(-0.95, 0.95, outL + ditherOffset(fpdL));
        outR = juce::jlimit(-0.95, 0.95, outR + ditherOffset(fpdR));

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

    // Update UI meter/telemetry atomics (sample-rate / block-size independent ballistics).
    // HardwareLookAndFeel::drawVUMeter maps 0.708 -> 0 VU and 1.0 -> +3 VU (red full scale).
    // Normalizing RMS-weighted output peak against the 0.95 brickwall ceiling makes hot/limited
    // audio swing cleanly into 0..+3 VU instead of stalling at ~67%.
    const double blockDt = static_cast<double>(numSamples) / sr;
    const double blockRms = std::sqrt(blockSumSq / static_cast<double>(numSamples));
    const double targetVu = juce::jlimit(0.0, 1.0, (0.65 * blockPeak + 0.35 * blockRms) / 0.95);
    const double vuAtk = 1.0 - std::exp(-blockDt / 0.040);
    const double vuRel = 1.0 - std::exp(-blockDt / 0.280);
    vuBallistic += (targetVu - vuBallistic) * (targetVu > vuBallistic ? vuAtk : vuRel);
    vuLevel.store(static_cast<float>(vuBallistic), std::memory_order_relaxed);

    // Peak/Limit lamp fires whenever the pre-limiter peak hits >=0.90 (-0.9 dBFS) or ceiling clips.
    if (preLimitPeak >= 0.90 || blockPeak >= 0.93)
        uiPeakHoldSec = 0.45;
    else if (uiPeakHoldSec > 0.0)
        uiPeakHoldSec = std::max(0.0, uiPeakHoldSec - blockDt);
    peakFlag.store(uiPeakHoldSec > 0.0 ? 1.0f : 0.0f, std::memory_order_relaxed);

    if (envEnabled)
    {
        envStageUi.store(static_cast<int>(spuEnv.stage), std::memory_order_relaxed);
        envPlayhead.store(envPlayheadPos(envAtkShift, envDecShift, envRelShift,
                                         static_cast<int>(spuEnv.stage), spuEnv.stagePos),
                          std::memory_order_relaxed);
        gateLit.store(envHoldOn || (envTrigEnv > 0.015), std::memory_order_relaxed);
    }
    else
    {
        envStageUi.store(0, std::memory_order_relaxed);
        envPlayhead.store(-1.0f, std::memory_order_relaxed);
        gateLit.store(false, std::memory_order_relaxed);
    }
    juce::ignoreUnused(lastEnvVal);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) { render(buffer); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&) { render(buffer); }

// =============================================================================
// State Persistence (works seamlessly with BasePluginEditor::PresetBar!)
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
// Editor GUI — Dual-Page Hardware Rack (MAIN + RAW REGS 35-Register Matrix)
// =============================================================================
class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    class KnobWidget final : public juce::Component,
                             private juce::AudioProcessorParameter::Listener
    {
    public:
        KnobWidget(HardwareLookAndFeel& l, juce::AudioProcessorParameter& p,
                   const juce::String& labelText, Knob knobStyle,
                   std::function<juce::String(float)> valueFmt = {},
                   std::function<void()> onHover = {})
            : ui(l), param(p), label(labelText), formatter(std::move(valueFmt)), hoverCb(std::move(onHover))
        {
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                                       juce::MathConstants<float>::pi * 2.75f, true);
            slider.setRange(0.0, 1.0, 0.0);
            slider.setDoubleClickReturnValue(true, param.getDefaultValue());
            slider.setLookAndFeel(&ui);
            HardwareLookAndFeel::setKnobStyle(slider, knobStyle);
            slider.setValue(param.getValue(), juce::dontSendNotification);

            slider.onDragStart = [this] { dragging = true; param.beginChangeGesture(); };
            slider.onDragEnd = [this] { dragging = false; param.endChangeGesture(); };
            slider.onValueChange = [this]
            {
                if (!syncing)
                {
                    param.setValueNotifyingHost(static_cast<float>(slider.getValue()));
                    repaint();
                }
            };
            addAndMakeVisible(slider);
            param.addListener(this);
        }

        ~KnobWidget() override
        {
            param.removeListener(this);
            slider.setLookAndFeel(nullptr);
        }

        void resized() override
        {
            auto b = getLocalBounds();
            b.removeFromBottom(formatter ? 25 : 15);
            b.removeFromTop(2);
            const int d = std::min(b.getWidth(), b.getHeight());
            slider.setBounds(b.withSizeKeepingCentre(d, d));
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds();
            g.setColour(juce::Colour(0xFFE8E3D9));
            g.setFont(ui.makeBoldFont(formatter ? 9.5f : 10.0f));
            const int labelY = formatter ? (b.getHeight() - 25) : (b.getHeight() - 15);
            g.drawText(label, 0, labelY, b.getWidth(), 13, juce::Justification::centred, false);

            if (formatter)
            {
                const juce::Rectangle<float> vr(3.0f, static_cast<float>(b.getHeight() - 13),
                                                static_cast<float>(b.getWidth() - 6), 12.0f);
                g.setColour(juce::Colour(0xFF101316));
                g.fillRoundedRectangle(vr, 2.0f);
                g.setColour(juce::Colour(0xFF0A0C0E));
                g.drawRoundedRectangle(vr, 2.0f, 0.8f);
                g.setColour(juce::Colour(0xFFA8EAB9));
                g.setFont(ui.makeMediumFont(8.8f));
                g.drawText(formatter(param.getValue()), vr.toNearestInt(), juce::Justification::centred, false);
            }
        }

        void mouseEnter(const juce::MouseEvent&) override { if (hoverCb) hoverCb(); }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acq_rel) && !dragging)
            {
                syncing = true;
                slider.setValue(param.getValue(), juce::dontSendNotification);
                syncing = false;
                repaint();
            }
        }

    private:
        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter& param;
        juce::Slider slider;
        juce::String label;
        std::function<juce::String(float)> formatter;
        std::function<void()> hoverCb;
        std::atomic<bool> dirty { false };
        bool dragging = false;
        bool syncing = false;
    };

    class LedBtn final : public juce::Component,
                         private juce::AudioProcessorParameter::Listener
    {
    public:
        LedBtn(HardwareLookAndFeel& l, juce::AudioProcessorParameter& p,
               const juce::String& text, int choiceIdx = -1, int numChoices = 2,
               juce::Colour ledCol = juce::Colour(0xFFE44C35))
            : ui(l), param(&p), label(text), choice(choiceIdx), choices(numChoices), colour(ledCol)
        {
            setRepaintsOnMouseActivity(true);
            param->addListener(this);
        }

        LedBtn(HardwareLookAndFeel& l, const juce::String& text,
               std::function<bool()> isActiveFn, std::function<void()> onClickFn,
               juce::Colour ledCol = juce::Colour(0xFFE44C35))
            : ui(l), label(text), colour(ledCol),
              activeQuery(std::move(isActiveFn)), clickAction(std::move(onClickFn))
        {
            setRepaintsOnMouseActivity(true);
        }

        ~LedBtn() override
        {
            if (param) param->removeListener(this);
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            const float ledSz = std::min(15.0f, b.getHeight() - 3.0f);
            const juce::Rectangle<float> ledRect(b.getX() + 1.0f, b.getCentreY() - ledSz * 0.5f, ledSz, ledSz);
            const bool active = queryActive();
            ui.drawLedButton(g, ledRect, active, isMouseOver(), colour);

            g.setColour(active ? juce::Colour(0xFFF7F4EE) : juce::Colour(0xFFC8C2B6));
            g.setFont(ui.makeBoldFont(9.5f));
            const auto txtRect = b.withLeft(ledRect.getRight() + 3.0f);
            g.drawText(label, txtRect.toNearestInt(), juce::Justification::centredLeft, false);
        }

        void mouseDown(const juce::MouseEvent&) override
        {
            if (clickAction)
            {
                clickAction();
                repaint();
                return;
            }
            if (!param) return;
            param->beginChangeGesture();
            if (choice < 0)
            {
                param->setValueNotifyingHost(param->getValue() >= 0.5f ? 0.0f : 1.0f);
            }
            else
            {
                const float denom = static_cast<float>(std::max(1, choices - 1));
                param->setValueNotifyingHost(static_cast<float>(choice) / denom);
            }
            param->endChangeGesture();
            repaint();
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acq_rel))
                repaint();
        }

    private:
        bool queryActive() const noexcept
        {
            if (activeQuery) return activeQuery();
            if (!param) return false;
            if (choice < 0) return param->getValue() >= 0.5f;
            const int cur = juce::roundToInt(param->getValue() * static_cast<float>(std::max(1, choices - 1)));
            return cur == choice;
        }

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter* param = nullptr;
        juce::String label;
        int choice = -1;
        int choices = 2;
        juce::Colour colour;
        std::function<bool()> activeQuery;
        std::function<void()> clickAction;
        std::atomic<bool> dirty { false };
    };

    class MixFader final : public juce::Component,
                           private juce::AudioProcessorParameter::Listener
    {
    public:
        MixFader(HardwareLookAndFeel& l, juce::AudioProcessorParameter& p, const juce::String& title)
            : ui(l), param(p), label(title)
        {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setRange(0.0, 1.0, 0.0);
            slider.setDoubleClickReturnValue(true, param.getDefaultValue());
            slider.setLookAndFeel(&ui);
            slider.setValue(param.getValue(), juce::dontSendNotification);
            slider.onDragStart = [this] { dragging = true; param.beginChangeGesture(); };
            slider.onDragEnd = [this] { dragging = false; param.endChangeGesture(); };
            slider.onValueChange = [this]
            {
                if (!syncing)
                {
                    param.setValueNotifyingHost(static_cast<float>(slider.getValue()));
                    repaint();
                }
            };
            addAndMakeVisible(slider);
            param.addListener(this);
        }

        ~MixFader() override
        {
            param.removeListener(this);
            slider.setLookAndFeel(nullptr);
        }

        void resized() override
        {
            auto b = getLocalBounds();
            b.removeFromTop(16);
            b.removeFromBottom(14);
            slider.setBounds(b);
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds();
            g.setColour(juce::Colour(0xFFE8E3D9));
            g.setFont(ui.makeBoldFont(10.0f));
            g.drawText(label + "  " + juce::String(juce::roundToInt(param.getValue() * 100.0f)) + "%",
                       0, 0, b.getWidth(), 15, juce::Justification::centred, false);
            g.setColour(juce::Colour(0xFFB8B2A6));
            g.setFont(ui.makeMediumFont(8.5f));
            g.drawText("DRY", 4, b.getHeight() - 14, 36, 12, juce::Justification::centredLeft, false);
            g.drawText("WET", b.getWidth() - 40, b.getHeight() - 14, 36, 12, juce::Justification::centredRight, false);
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acq_rel) && !dragging)
            {
                syncing = true;
                slider.setValue(param.getValue(), juce::dontSendNotification);
                syncing = false;
                repaint();
            }
        }

    private:
        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter& param;
        juce::Slider slider;
        juce::String label;
        std::atomic<bool> dirty { false };
        bool dragging = false;
        bool syncing = false;
    };

    class AdsrWidget final : public juce::Component,
                             private juce::AudioProcessorParameter::Listener
    {
    public:
        AdsrWidget(HardwareLookAndFeel& l,
                   juce::AudioProcessorParameter& a, juce::AudioProcessorParameter& d,
                   juce::AudioProcessorParameter& s, juce::AudioProcessorParameter& r,
                   std::atomic<float>& playheadAtomic)
            : ui(l), params{ &a, &d, &s, &r }, playhead(playheadAtomic)
        {
            for (auto* p : params) p->addListener(this);
        }

        ~AdsrWidget() override
        {
            for (auto* p : params) p->removeListener(this);
        }

        void paint(juce::Graphics& g) override
        {
            HardwareLookAndFeel::ADSR env;
            env.attack = params[0]->getValue();
            env.decay = params[1]->getValue();
            env.sustain = params[2]->getValue();
            env.release = params[3]->getValue();
            env.activeNode = dragNode >= 0 ? dragNode : hoverNode;
            env.playhead = shownPlayhead;
            ui.drawADSRDisplay(g, getLocalBounds().toFloat(), env);
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const int h = hitTestNode(e.position);
            if (h != hoverNode) { hoverNode = h; repaint(); }
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            if (dragNode < 0 && hoverNode >= 0) { hoverNode = -1; repaint(); }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            dragNode = hitTestNode(e.position);
            if (dragNode < 0) return;
            for (auto* p : params) p->beginChangeGesture();
            applyDrag(e.position);
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (dragNode >= 0) applyDrag(e.position);
        }

        void mouseUp(const juce::MouseEvent&) override
        {
            if (dragNode < 0) return;
            for (auto* p : params) p->endChangeGesture();
            dragNode = -1;
            repaint();
        }

        void syncIfDirty()
        {
            const float ph = playhead.load(std::memory_order_relaxed);
            const bool phChanged = std::abs(ph - shownPlayhead) > 0.004f;
            if (dirty.exchange(false, std::memory_order_acq_rel) || phChanged)
            {
                shownPlayhead = ph;
                repaint();
            }
        }

    private:
        int hitTestNode(juce::Point<float> pos) const
        {
            HardwareLookAndFeel::ADSR env;
            env.attack = params[0]->getValue();
            env.decay = params[1]->getValue();
            env.sustain = params[2]->getValue();
            env.release = params[3]->getValue();
            const auto pts = HardwareLookAndFeel::adsrNodePoints(getLocalBounds().toFloat(), env);
            int best = -1;
            float bestD = 14.0f;
            for (size_t i = 0; i < pts.size(); ++i)
            {
                const float d = pos.getDistanceFrom(pts[i]);
                if (d < bestD) { bestD = d; best = static_cast<int>(i); }
            }
            return best;
        }

        void applyDrag(juce::Point<float> pos)
        {
            HardwareLookAndFeel::ADSR env;
            env.attack = params[0]->getValue();
            env.decay = params[1]->getValue();
            env.sustain = params[2]->getValue();
            env.release = params[3]->getValue();
            const auto next = HardwareLookAndFeel::dragADSRNode(getLocalBounds().toFloat(), env, dragNode, pos);
            params[0]->setValueNotifyingHost(next.attack);
            params[1]->setValueNotifyingHost(next.decay);
            params[2]->setValueNotifyingHost(next.sustain);
            params[3]->setValueNotifyingHost(next.release);
            repaint();
        }

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        std::array<juce::AudioProcessorParameter*, 4> params;
        std::atomic<float>& playhead;
        std::atomic<bool> dirty { false };
        int hoverNode = -1;
        int dragNode = -1;
        float shownPlayhead = -1.0f;
    };

    // Custom CRT widget visualizing the 512 KB PS1 SPU RAM & Reverb Work Area.
    class RamMapWidget final : public juce::Component
    {
    public:
        RamMapWidget(HardwareLookAndFeel& l, PluginProcessor& proc)
            : ui(l), owner(proc) {}

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            g.setColour(juce::Colour(0xFF0A0D0E));
            g.fillRoundedRectangle(b, 4.0f);
            g.setColour(juce::Colour(0xFF3E4449));
            g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

            const auto inner = b.reduced(8.0f, 6.0f);
            const uint16_t mbase = owner.mbaseUi.load(std::memory_order_relaxed);
            const uint32_t bytesUsed = owner.revBytesUi.load(std::memory_order_relaxed);
            const bool overflow = owner.revOverflowUi.load(std::memory_order_relaxed);
            const uint32_t baseByte = static_cast<uint32_t>(mbase) * 8u;
            const bool glitchZone = baseByte < 0x48000u;

            // Header line
            char hdr[96] {};
            std::snprintf(hdr, sizeof(hdr), "512 KB SPU RAM  ·  mBASE=%04Xh (%05Xh)  ·  WORK=%.1f KB%s",
                          mbase, baseByte, static_cast<double>(bytesUsed) / 1024.0,
                          overflow ? "  [BEYOND HW]" : (glitchZone ? "  [WRAP RISK]" : ""));
            g.setFont(ui.makeBoldFont(9.0f));
            g.setColour(overflow ? juce::Colour(0xFFE85A4F)
                                 : (glitchZone ? juce::Colour(0xFFE0A84B) : juce::Colour(0xFF7CD9A3)));
            g.drawText(hdr, static_cast<int>(inner.getX()), static_cast<int>(inner.getY()),
                       static_cast<int>(inner.getWidth()), 13, juce::Justification::centredLeft, false);

            // Bar track representing 0x00000 .. 0x7FFFF
            const juce::Rectangle<float> bar(inner.getX(), inner.getY() + 18.0f, inner.getWidth(), 18.0f);
            g.setColour(juce::Colour(0xFF171C1F));
            g.fillRoundedRectangle(bar, 2.0f);

            // Capture buffers (first 4 KB)
            const float capW = std::max(3.0f, bar.getWidth() * (4096.0f / 524288.0f));
            g.setColour(juce::Colour(0xFF476985));
            g.fillRect(bar.getX(), bar.getY(), capW, bar.getHeight());

            // 48000h safe threshold tick
            const float safeX = bar.getX() + bar.getWidth() * (0x48000f / 524288.0f);
            g.setColour(juce::Colour(0xFFE0A84B).withAlpha(0.55f));
            g.drawVerticalLine(static_cast<int>(safeX), bar.getY() - 2.0f, bar.getBottom() + 2.0f);

            // Active Reverb Work Area growing leftward from 7FFFFh
            const float revFrac = juce::jlimit(0.01f, 1.0f, static_cast<float>(bytesUsed) / 524288.0f);
            const float revW = bar.getWidth() * revFrac;
            const juce::Colour fillCol = overflow ? juce::Colour(0xFFD94A3D)
                                                  : (glitchZone ? juce::Colour(0xFFD9953B) : juce::Colour(0xFF4CC384));
            g.setColour(fillCol.withAlpha(0.75f));
            g.fillRect(bar.getRight() - revW, bar.getY() + 1.0f, revW, bar.getHeight() - 2.0f);

            // Tick labels
            g.setFont(ui.makeMediumFont(8.0f));
            g.setColour(juce::Colour(0xFF7D858B));
            const int ty = static_cast<int>(bar.getBottom() + 2.0f);
            g.drawText("CAP", static_cast<int>(bar.getX()), ty, 32, 11, juce::Justification::centredLeft, false);
            g.drawText("ADPCM SAMPLES", static_cast<int>(bar.getX() + capW + 6.0f), ty, 120, 11,
                       juce::Justification::centredLeft, false);
            g.drawText("48000h", static_cast<int>(safeX - 20.0f), ty, 44, 11, juce::Justification::centred, false);
            g.drawText("7FFFFh", static_cast<int>(bar.getRight() - 40.0f), ty, 40, 11,
                       juce::Justification::centredRight, false);
        }

        void refreshIfChanged()
        {
            const uint32_t b = owner.revBytesUi.load(std::memory_order_relaxed);
            const uint16_t m = owner.mbaseUi.load(std::memory_order_relaxed);
            if (b != lastBytes || m != lastMbase)
            {
                lastBytes = b;
                lastMbase = m;
                repaint();
            }
        }

    private:
        HardwareLookAndFeel& ui;
        PluginProcessor& owner;
        uint32_t lastBytes = 0;
        uint16_t lastMbase = 0;
    };

    class VuMeterWidget final : public juce::Component
    {
    public:
        VuMeterWidget(HardwareLookAndFeel& l, PluginProcessor& p) : ui(l), owner(p) {}
        void paint(juce::Graphics& g) override
        {
            ui.drawVUMeter(g, getLocalBounds().toFloat(), shownLevel);
        }
        void refresh()
        {
            const float lv = owner.vuLevel.load(std::memory_order_relaxed);
            if (std::abs(lv - shownLevel) > 0.005f)
            {
                shownLevel = lv;
                repaint();
            }
        }
    private:
        HardwareLookAndFeel& ui;
        PluginProcessor& owner;
        float shownLevel = 0.0f;
    };

    class PagePanel final : public juce::Component
    {
    public:
        explicit PagePanel(std::function<void(juce::Graphics&)> painter)
            : drawFn(std::move(painter)) {}
        void paint(juce::Graphics& g) override { if (drawFn) drawFn(g); }
    private:
        std::function<void(juce::Graphics&)> drawFn;
    };

    explicit Editor(PluginProcessor& owner)
        : BasePluginEditor(owner, CustomPanel{}), proc(owner)
    {
        setSize(1080, 804);

        // --- Top strip (y=48..76): 10 Hardware Preset LED buttons + MAIN/RAW/CLR ---
        for (int i = 0; i < 10; ++i)
        {
            auto btn = std::make_unique<LedBtn>(
                hardware(),
                psxspu::kReverbPresets[static_cast<size_t>(i)].shortLabel,
                [this, i] { return proc.detectHardwarePreset() == i; },
                [this, i]
                {
                    proc.loadHardwarePreset(i);
                    statusText = juce::String("Loaded PS1 Preset: ")
                        + psxspu::kReverbPresets[static_cast<size_t>(i)].name;
                    repaint();
                },
                juce::Colour(0xFFE44C35));
            addAndMakeVisible(*btn);
            btn->setBounds(18 + i * 74, 51, 70, 22);
            topButtons.push_back(std::move(btn));
        }

        auto makeTopBtn = [&](const juce::String& text, int x, int w, juce::Colour col,
                              std::function<bool()> activeFn, std::function<void()> clickFn)
        {
            auto btn = std::make_unique<LedBtn>(hardware(), text, std::move(activeFn), std::move(clickFn), col);
            addAndMakeVisible(*btn);
            btn->setBounds(x, 51, w, 22);
            topButtons.push_back(std::move(btn));
        };

        makeTopBtn("MAIN", 808, 66, juce::Colour(0xFF4CC384),
                   [this] { return !showRawPage; },
                   [this] { showRawPage = false; updatePageVisibility(); });
        makeTopBtn("RAW REGS", 880, 96, juce::Colour(0xFFD9953B),
                   [this] { return showRawPage; },
                   [this] { showRawPage = true; updatePageVisibility(); });
        makeTopBtn("CLR RAM", 984, 82, juce::Colour(0xFF5FA8E8),
                   [this] { return clearFlashTicks > 0; },
                   [this]
                   {
                       proc.requestClearReverbBuffer(true);
                       clearFlashTicks = 8; // ~260 ms cyan confirmation flash
                       statusText = "Reverb work area cleared (0000h) — 45 ms silence flush";
                       repaint();
                   });

        // --- Page containers ---
        mainPage = std::make_unique<PagePanel>([this](juce::Graphics& g) { paintMainPage(g); });
        rawPage  = std::make_unique<PagePanel>([this](juce::Graphics& g) { paintRawPage(g); });
        addAndMakeVisible(*mainPage);
        addChildComponent(*rawPage);
        mainPage->setBounds(0, 80, 1080, 598);
        rawPage->setBounds(0, 80, 1080, 598);

        buildMainPage();
        buildRawPage();
        buildShapingBar();
        updatePageVisibility();
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);

        // Recessed preset & mode bar background (matches HardwareLookAndFeel dark panel)
        const juce::Rectangle<float> strip(12.0f, 47.0f, 1056.0f, 29.0f);
        g.setColour(juce::Colour(0xFF252420));
        g.fillRoundedRectangle(strip, 3.0f);
        g.setColour(juce::Colour(0xFF151412));
        g.drawRoundedRectangle(strip.reduced(0.5f), 3.0f, 1.0f);
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.55f));
        g.drawHorizontalLine(48, strip.getX() + 3.0f, strip.getRight() - 3.0f);
        g.drawVerticalLine(796, 51.0f, 72.0f);

        // Unified general / post-SPU Reverb Shaping module (always visible on MAIN + RAW REGS)
        drawModuleBox(g, { 14, 678, 1052, 104 }, "REVERB SHAPING · CORE & SPACE (POST-SPU)");

        // Bottom tiny status hint strip
        g.setColour(juce::Colour(0xFFC8C2B6));
        g.setFont(hardware().makeMediumFont(9.0f));
        g.drawText(statusText, 18, 785, 1044, 15, juce::Justification::centredLeft, false);
    }

    void refreshMeters() override
    {
        for (auto& b : topButtons) b->syncIfDirty();
        for (auto& k : knobs) k->syncIfDirty();
        for (auto& b : leds) b->syncIfDirty();
        if (mixFader) mixFader->syncIfDirty();
        if (adsrWidget) adsrWidget->syncIfDirty();
        if (mainRamMap) mainRamMap->refreshIfChanged();
        if (rawRamMap) rawRamMap->refreshIfChanged();
        if (vuMeter) vuMeter->refresh();
        if (clearFlashTicks > 0)
        {
            --clearFlashTicks;
            if (!topButtons.empty())
                topButtons.back()->repaint();
        }

        // Readouts / lamps repaint lightly inside visible page
        if (!showRawPage && mainPage)
        {
            mainPage->repaint(24, 266, 224, 22);   // VxPitch readout
            mainPage->repaint(24, 570, 224, 18);   // Noise readout
            mainPage->repaint(452, 470, 54, 42);   // Gate lamp
            mainPage->repaint(1014, 126, 44, 18);  // LIM / Peak lamp
        }
    }

private:
    void updatePageVisibility()
    {
        mainPage->setVisible(!showRawPage);
        rawPage->setVisible(showRawPage);
        for (auto& b : topButtons) b->repaint();
        repaint();
    }

    void drawModuleBox(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title)
    {
        const auto rf = r.toFloat();
        g.setColour(juce::Colour(0xFF272622));
        g.fillRoundedRectangle(rf, 4.0f);
        g.setColour(juce::Colour(0xFF151412));
        g.drawRoundedRectangle(rf.reduced(0.5f), 4.0f, 1.0f);
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.55f));
        g.drawHorizontalLine(r.getY() + 1, rf.getX() + 4.0f, rf.getRight() - 4.0f);

        // Header label strip (bright warm white on dark brushed rack panel)
        g.setColour(juce::Colour(0xFFF0ECE4));
        g.setFont(hardware().makeBoldFont(10.5f));
        g.drawText(title, r.getX() + 14, r.getY() + 6, r.getWidth() - 28, 14,
                   juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.70f));
        g.drawHorizontalLine(r.getY() + 23, rf.getX() + 8.0f, rf.getRight() - 8.0f);

        // Tiny corner hardware screws
        auto screw = [&](float sx, float sy)
        {
            g.setColour(juce::Colour(0xFF6E6B63));
            g.fillEllipse(sx - 2.9f, sy - 2.9f, 5.8f, 5.8f);
            g.setColour(juce::Colour(0xFF181715));
            g.fillEllipse(sx - 2.1f, sy - 2.1f, 4.2f, 4.2f);
            g.setColour(juce::Colour(0xFF8C887E));
            g.drawLine(sx - 1.4f, sy - 0.9f, sx + 1.4f, sy + 0.9f, 0.8f);
        };
        screw(rf.getX() + 6.0f, rf.getY() + 6.0f);
        screw(rf.getRight() - 6.0f, rf.getY() + 6.0f);
        screw(rf.getX() + 6.0f, rf.getBottom() - 6.0f);
        screw(rf.getRight() - 6.0f, rf.getBottom() - 6.0f);
    }

    void addKnob(juce::Component& parent, Param idx, const juce::String& label,
                 int x, int y, int w, int h, Knob style,
                 std::function<juce::String(float)> fmt = {},
                 const juce::String& desc = {})
    {
        auto* p = proc.allParams[idx];
        auto cb = desc.isNotEmpty()
            ? std::function<void()>([this, desc] { statusText = desc; repaint(12, 784, 1056, 18); })
            : std::function<void()>{};
        auto k = std::make_unique<KnobWidget>(hardware(), *p, label, style, std::move(fmt), std::move(cb));
        parent.addAndMakeVisible(*k);
        k->setBounds(x, y, w, h);
        knobs.push_back(std::move(k));
    }

    void addLed(juce::Component& parent, Param idx, const juce::String& label,
                int x, int y, int w, int h, int choice = -1, int choices = 2,
                juce::Colour col = juce::Colour(0xFFE44C35))
    {
        auto b = std::make_unique<LedBtn>(hardware(), *proc.allParams[idx], label, choice, choices, col);
        parent.addAndMakeVisible(*b);
        b->setBounds(x, y, w, h);
        leds.push_back(std::move(b));
    }

    void buildMainPage()
    {
        // Note: coordinates inside mainPage are offset by y - 80.
        // --- Module 1: ADPCM & PITCH (x=14..262, y=4..298) ---
        addLed(*mainPage, adpcmOn,    "ADPCM",  24, 34, 68, 20);
        addLed(*mainPage, gaussOn,    "GAUSS",  102, 34, 68, 20, -1, 2, juce::Colour(0xFF4CC384));
        addLed(*mainPage, pmonGlitch, "SIGN!",  180, 34, 68, 20, -1, 2, juce::Colour(0xFFD9953B));

        addKnob(*mainPage, adpcmAmt, "AMT", 24, 60, 72, 82, Knob::SilverRed,
                [this](float) { return juce::String(juce::roundToInt(proc.pAdpcmAmt->get() * 100.0f)) + "%"; },
                "Wet/dry blend for 4-bit PS1 SPU-ADPCM block quantization");
        addKnob(*mainPage, adpcmShift, "SHIFT", 102, 60, 72, 82, Knob::PointerIvory,
                [this](float) { const int v = proc.pAdpcmShift->get(); return v == 0 ? "AUTO" : ("Shift " + juce::String(v - 1)); },
                "ADPCM quantizer shift (AUTO = 4-bit adaptive, Shift 0..12 = fixed grit)");
        addKnob(*mainPage, adpcmFilter, "FILTER", 180, 60, 72, 82, Knob::PointerIvory,
                [this](float) { return proc.pAdpcmFilter->getCurrentChoiceName(); },
                "ADPCM 2-tap IIR predictor filter preset (F0..F4)");

        addKnob(*mainPage, vxPitch, "PITCH", 30, 152, 108, 104, Knob::FlutedSilver,
                [this](float) { return formatVxPitch(proc.pVxPitch->get()); },
                "Dual-grain pitch shifter (-24 to +24 st, 1000h = 0.0 st unity; VxPitch)");
        addKnob(*mainPage, pmonAmt, "PMON", 150, 160, 92, 92, Knob::PointerBlue,
                [this](float) { return juce::String(juce::roundToInt(proc.pPmonAmt->get() * 100.0f)) + "%"; },
                "Envelope-normalized cross-channel pitch modulation (L/R vibrato & FM)");

        // --- Module 2: NOISE GEN (x=14..262, y=310..596) ---
        addKnob(*mainPage, noiseShift, "SHIFT", 32, 344, 96, 100, Knob::SilverRed,
                [this](float) { return "S" + juce::String(proc.pNoiseShift->get()); },
                "LFSR noise clock divider shift (0..15; higher = lower frequency, SPUCNT bits 13-10)");
        addKnob(*mainPage, noiseStep, "STEP", 144, 344, 96, 100, Knob::SilverRed,
                [this](float)
                {
                    const int s = proc.pNoiseExt->get()
                        ? proc.pNoiseStep->get()
                        : juce::jlimit(4, 7, proc.pNoiseStep->get());
                    return juce::String(s) + "x";
                },
                "LFSR noise step multiplier (4x..7x PS1 hardware, 4x..15x extended; SPUCNT bits 9-8)");

        addKnob(*mainPage, noiseMix, "MIX", 38, 456, 84, 90, Knob::PointerBlack,
                [this](float) { return juce::String(juce::roundToInt(proc.pNoiseMix->get() * 100.0f)) + "%"; },
                "Blend 16-bit LFSR noise into signal path");
        addKnob(*mainPage, noiseFollow, "FOLLOW", 148, 456, 84, 90, Knob::PointerBlue,
                [this](float) { return juce::String(juce::roundToInt(proc.pNoiseFollow->get() * 100.0f)) + "%"; },
                "0% = constant floor · 100% = dynamic envelope gate (silent in pauses)");

        addLed(*mainPage, noiseToRev, "TO REV ONLY", 28, 550, 114, 20, -1, 2, juce::Colour(0xFF4CC384));
        addLed(*mainPage, noiseExt,   "EXT STEP",    152, 550, 96, 20, -1, 2, juce::Colour(0xFFD9953B));

        // --- Module 3: ENV / SWEEP (x=272..526, y=4..596) ---
        adsrWidget = std::make_unique<AdsrWidget>(
            hardware(),
            *proc.allParams[envAtk], *proc.allParams[envDec],
            *proc.allParams[envSus], *proc.allParams[envRel],
            proc.envPlayhead);
        mainPage->addAndMakeVisible(*adsrWidget);
        adsrWidget->setBounds(284, 34, 230, 118);

        addLed(*mainPage, envOn,   "ENV ON", 284, 162, 74, 20);
        addLed(*mainPage, envExp,  "EXP",    368, 162, 60, 20, -1, 2, juce::Colour(0xFF4CC384));
        addLed(*mainPage, envHold, "HOLD",   436, 162, 74, 20, -1, 2, juce::Colour(0xFFD9953B));

        addKnob(*mainPage, envAtk, "ATTACK", 294, 196, 98, 98, Knob::SilverRed,
                [this](float) { return formatEnvMs(envAtkMs(proc.pEnvAtk->get())); },
                "ADSR Attack time (1 ms .. 2.5 s, PS1 fake-exp slowdown when EXP is on)");
        addKnob(*mainPage, envDec, "DECAY", 408, 196, 98, 98, Knob::SilverRed,
                [this](float) { return formatEnvMs(envDecMs(proc.pEnvDec->get())); },
                "ADSR Decay time (10 ms .. 3.0 s, always exponential)");
        addKnob(*mainPage, envSus, "SUSTAIN", 294, 306, 98, 98, Knob::SilverRed,
                [this](float) { return juce::String(juce::roundToInt(static_cast<double>(proc.pEnvSus->get() + 1) * 100.0 / 16.0)) + "%"; },
                "ADSR Sustain level (6% .. 100%)");
        addKnob(*mainPage, envRel, "RELEASE", 408, 306, 98, 98, Knob::SilverRed,
                [this](float) { return formatEnvMs(envRelMs(proc.pEnvRel->get())); },
                "ADSR Release time (15 ms .. 4.0 s, linear or exponential)");

        addKnob(*mainPage, sweepAmt, "SWEEP PAN / PHASE", 312, 444, 118, 108, Knob::PointerBrown,
                [this](float) { return juce::String::formatted("%+.0f%%", proc.pSweepAmt->get() * 100.0f); },
                "+ = stereo auto-pan sweep · - = R polarity phase sweep (dry + wet)");

        // --- Module 4: REVERB CORE (x=536..870, y=4..596) ---
        mainRamMap = std::make_unique<RamMapWidget>(hardware(), proc);
        mainPage->addAndMakeVisible(*mainRamMap);
        mainRamMap->setBounds(548, 34, 310, 62);

        addLed(*mainPage, revClock, "22k",  548, 106, 48, 20, 0, 3, juce::Colour(0xFF4CC384));
        addLed(*mainPage, revClock, "11k",  598, 106, 48, 20, 1, 3, juce::Colour(0xFFD9953B));
        addLed(*mainPage, revClock, "FULL", 648, 106, 56, 20, 2, 3, juce::Colour(0xFF5FA8E8));

        addLed(*mainPage, revBits, "16b", 720, 106, 46, 20, 0, 3, juce::Colour(0xFF4CC384));
        addLed(*mainPage, revBits, "8b",  768, 106, 44, 20, 1, 3, juce::Colour(0xFFD9953B));
        addLed(*mainPage, revBits, "FLT", 812, 106, 48, 20, 2, 3, juce::Colour(0xFF5FA8E8));

        addLed(*mainPage, revFreeze,     "FREEZE",   548, 132, 84, 20, -1, 2, juce::Colour(0xFF5FA8E8));
        addLed(*mainPage, revIirBug,     "vIIR BUG", 646, 132, 98, 20, -1, 2, juce::Colour(0xFFE44C35));
        addLed(*mainPage, revWrapGlitch, "WRAP GLT", 756, 132, 102, 20, -1, 2, juce::Colour(0xFFD9953B));

        // Row 3: vIIR, vWALL, XFEED (SIZE / DECAY / shaping live together in bottom strip!)
        addKnob(*mainPage, reg_vIIR, "vIIR", 564, 166, 86, 92, Knob::PointerBrown,
                [this](float) { return formatSignedPct(proc.pRegs[5]->get()); },
                "1F801DC4h: Reflection Volume 1 (IIR damping)");
        addKnob(*mainPage, reg_vWALL, "vWALL", 660, 166, 86, 92, Knob::PointerBrown,
                [this](float) { return formatSignedPct(proc.pRegs[10]->get()); },
                "1F801DCEh: Reflection Volume 2 (wall feedback)");
        addKnob(*mainPage, revXfeed, "XFEED", 756, 166, 86, 92, Knob::PointerBlue,
                [this](float) { return juce::String(juce::roundToInt(proc.pRevXfeed->get() * 100.0f)) + "%"; },
                "Crossfeed stereo L/R into reverb reflections");

        // Row 4: vCOMB1..4
        addKnob(*mainPage, reg_vCOMB1, "vCOMB1", 548, 286, 76, 90, Knob::PointerIvory,
                [this](float) { return formatSignedPct(proc.pRegs[6]->get()); },
                "1F801DC6h: Early echo comb tap 1 volume");
        addKnob(*mainPage, reg_vCOMB2, "vCOMB2", 626, 286, 76, 90, Knob::PointerIvory,
                [this](float) { return formatSignedPct(proc.pRegs[7]->get()); },
                "1F801DC8h: Early echo comb tap 2 volume");
        addKnob(*mainPage, reg_vCOMB3, "vCOMB3", 704, 286, 76, 90, Knob::PointerIvory,
                [this](float) { return formatSignedPct(proc.pRegs[8]->get()); },
                "1F801DCAh: Early echo comb tap 3 volume");
        addKnob(*mainPage, reg_vCOMB4, "vCOMB4", 782, 286, 76, 90, Knob::PointerIvory,
                [this](float) { return formatSignedPct(proc.pRegs[9]->get()); },
                "1F801DCCh: Early echo comb tap 4 volume");

        // Row 5: vAPF1/2, dAPF1/2, SKEW
        addKnob(*mainPage, reg_vAPF1, "vAPF1", 548, 404, 76, 86, Knob::PointerBlack,
                [this](float) { return formatSignedPct(proc.pRegs[11]->get()); },
                "Late allpass 1 feedback/density (safe +/-84%; best on drums/transients & high Mix; 1F801DD0h)");
        addKnob(*mainPage, reg_vAPF2, "vAPF2", 626, 404, 76, 86, Knob::PointerBlack,
                [this](float) { return formatSignedPct(proc.pRegs[12]->get()); },
                "Late allpass 2 feedback/density (safe +/-84%; best on drums/transients & high Mix; 1F801DD2h)");
        addKnob(*mainPage, reg_dAPF1, "dAPF1", 704, 404, 76, 86, Knob::PointerBlue,
                [this](float)
                {
                    const int ms = juce::roundToInt(static_cast<double>(proc.pRegs[3]->get()) * 4000.0 / 22050.0);
                    return juce::String(ms) + " ms";
                },
                "Late allpass 1 echo spacing (0..743 ms; isolated lane unless WRAP GLT; 1F801DC0h)");
        addKnob(*mainPage, reg_dAPF2, "dAPF2", 782, 404, 76, 86, Knob::PointerBlue,
                [this](float)
                {
                    const int ms = juce::roundToInt(static_cast<double>(proc.pRegs[4]->get()) * 4000.0 / 22050.0);
                    return juce::String(ms) + " ms";
                },
                "Late allpass 2 echo spacing (0..743 ms; isolated lane unless WRAP GLT; 1F801DC2h)");

        addKnob(*mainPage, revSkew, "STEREO SKEW", 636, 498, 134, 76, Knob::PointerBrown,
                [this](float) { return juce::String::formatted("%+.0f%%", proc.pRevSkew->get() * 100.0f); },
                "Asymmetric L/R reflection tap offset (+/-18%; gently damped in WRAP GLT)");

        // --- Module 5: I/O · OUTPUT (x=880..1066, y=4..596) ---
        vuMeter = std::make_unique<VuMeterWidget>(hardware(), proc);
        mainPage->addAndMakeVisible(*vuMeter);
        vuMeter->setBounds(892, 34, 162, 94);

        addKnob(*mainPage, reg_vLIN, "vLIN", 894, 146, 76, 88, Knob::PointerBlue,
                [this](float) { return formatSignedPct(proc.pRegs[33]->get()); },
                "Reverb tank input gain L (-100%..+100%, neg. inverts polarity; 1F801DFCh)");
        addKnob(*mainPage, reg_vRIN, "vRIN", 976, 146, 76, 88, Knob::PointerBlue,
                [this](float) { return formatSignedPct(proc.pRegs[34]->get()); },
                "Reverb tank input gain R (-100%..+100%, neg. inverts polarity; 1F801DFEh)");

        addKnob(*mainPage, reg_vLOUT, "vLOUT", 894, 248, 76, 88, Knob::SilverRed,
                [this](float) { return formatSignedPct(proc.pRegs[0]->get()); },
                "Reverb wet output gain L (-100%..+100%; 1F801D84h)");
        addKnob(*mainPage, reg_vROUT, "vROUT", 976, 248, 76, 88, Knob::SilverRed,
                [this](float) { return formatSignedPct(proc.pRegs[1]->get()); },
                "Reverb wet output gain R (-100%..+100%; 1F801D86h)");

        mixFader = std::make_unique<MixFader>(hardware(), *proc.allParams[mix], "MIX");
        mainPage->addAndMakeVisible(*mixFader);
        mixFader->setBounds(892, 358, 162, 62);

        addKnob(*mainPage, outGain, "OUT GAIN", 920, 434, 106, 98, Knob::FlutedSilver,
                [this](float) { return formatGainDb(proc.pOutGain->get()); },
                "Master output level (-inf to +6.0 dB; 0.0 dB = unity, limiter ceiling -0.45 dBFS)");

        addLed(*mainPage, monoTv, "MONO TV", 930, 550, 96, 22, -1, 2, juce::Colour(0xFFD9953B));
    }

    void buildShapingBar()
    {
        // Always-visible unified bottom bar: all 9 general / outer-space reverb controls together.
        // 1052 px wide (x=14..1066), 9 slots * 114 px = 1026 px centered cleanly!
        constexpr int startX = 27;
        constexpr int slotW = 114;
        constexpr int knobY = 702;
        constexpr int knobH = 76;

        auto placeShape = [&](int slot, Param idx, const juce::String& label, Knob style,
                              std::function<juce::String(float)> fmt, const juce::String& desc)
        {
            addKnob(*this, idx, label, startX + slot * slotW, knobY, slotW - 4, knobH,
                    style, std::move(fmt), desc);
        };

        placeShape(0, revPreDelay, "PRE-DELAY", Knob::PointerBlue,
                   [this](float)
                   {
                       const float v = proc.pRevPreDelay->get();
                       return v < 10.0f ? (juce::String(v, 1) + " ms") : (juce::String(juce::roundToInt(v)) + " ms");
                   },
                   "Pre-reverb stereo delay (0.0..250 ms; dry signal stays zero-latency)");
        placeShape(1, revSize, "SIZE", Knob::FlutedSilver,
                   [this](float) { return juce::String(proc.pRevSize->get(), 2) + "x"; },
                   "Room / RAM size scaler (0.10x..8.00x; scales all delay lines & tank length)");
        placeShape(2, revDecay, "DECAY", Knob::SilverRed,
                   [this](float) { return juce::String(juce::roundToInt(proc.pRevDecay->get() * 100.0f)) + "%"; },
                   "Wall feedback scaler (100% = preset vWALL; >100% extends tail safely to 94%)");
        placeShape(3, revLowCut, "LOW-CUT", Knob::PointerIvory,
                   [this](float)
                   {
                       const float v = proc.pRevLowCut->get();
                       return v <= 20.5f ? "OFF" : (juce::String(juce::roundToInt(v)) + " Hz");
                   },
                   "Wet-path 12 dB/oct Butterworth high-pass filter (20..600 Hz)");
        placeShape(4, revDamping, "DAMPING", Knob::PointerIvory,
                   [this](float)
                   {
                       const float v = proc.pRevDamping->get();
                       return v >= 19950.0f ? juce::String("OFF") : formatFreqHz(v);
                   },
                   "Wet-path 12 dB/oct Butterworth low-pass damping filter (800 Hz..20 kHz)");
        placeShape(5, revWidth, "WIDTH", Knob::PointerBrown,
                   [this](float) { return juce::String(juce::roundToInt(proc.pRevWidth->get() * 100.0f)) + "%"; },
                   "Post-reverb Mid/Side stereo spread (0% mono .. 100% PS1 .. 200% wide)");
        placeShape(6, revDiffusion, "DIFFUSION", Knob::PointerBlack,
                   [this](float) { return juce::String(juce::roundToInt(proc.pRevDiffusion->get() * 100.0f)) + "%"; },
                   "Post-tank 4-stage stereo allpass diffuser for silky clouds");
        placeShape(7, revModRate, "MOD RATE", Knob::PointerBlue,
                   [this](float) { return juce::String(proc.pRevModRate->get(), 2) + " Hz"; },
                   "Post-tank stereo chorus modulation LFO rate (0.05..5.00 Hz)");
        placeShape(8, revModDepth, "MOD DEPTH", Knob::PointerBlue,
                   [this](float) { return juce::String(juce::roundToInt(proc.pRevModDepth->get() * 100.0f)) + "%"; },
                   "Post-tank stereo chorus modulation depth (breaks metallic ringing)");
    }

    void buildRawPage()
    {
        // Top strip inside rawPage: RAM map + global SPU reverb registers (vLOUT/vROUT/mBASE/toggles)
        rawRamMap = std::make_unique<RamMapWidget>(hardware(), proc);
        rawPage->addAndMakeVisible(*rawRamMap);
        rawRamMap->setBounds(22, 12, 548, 62);

        addKnob(*rawPage, reg_vLOUT, "vLOUT 1D84h", 584, 2, 76, 82, Knob::PointerBrown,
                [this](float) { return formatHex16(proc.pRegs[0]->get()); },
                "Reverb wet output gain L (-8000h..+7FFFh; 1F801D84h)");
        addKnob(*rawPage, reg_vROUT, "vROUT 1D86h", 666, 2, 76, 82, Knob::PointerBrown,
                [this](float) { return formatHex16(proc.pRegs[1]->get()); },
                "Reverb wet output gain R (-8000h..+7FFFh; 1F801D86h)");
        addKnob(*rawPage, reg_mBASE, "mBASE 1DA2h", 748, 2, 82, 82, Knob::PointerIvory,
                [this](float) { return formatMbase(proc.pRegs[2]->get()); },
                "Work area start address (/8). Shows remaining KB in 512 KB SPU RAM (1F801DA2h)");

        addLed(*rawPage, revFreeze,     "FREEZE",   850, 12, 92, 20, -1, 2, juce::Colour(0xFF5FA8E8));
        addLed(*rawPage, revIirBug,     "vIIR BUG", 850, 34, 96, 20, -1, 2, juce::Colour(0xFFE44C35));
        addLed(*rawPage, revWrapGlitch, "WRAP GLT", 850, 56, 98, 20, -1, 2, juce::Colour(0xFFD9953B));

        addLed(*rawPage, revClock, "22k",  962, 12, 50, 20, 0, 3, juce::Colour(0xFF4CC384));
        addLed(*rawPage, revClock, "11k",  962, 34, 50, 20, 1, 3, juce::Colour(0xFFD9953B));
        addLed(*rawPage, revClock, "FULL", 962, 56, 56, 20, 2, 3, juce::Colour(0xFF5FA8E8));

        addLed(*rawPage, revBits, "16b", 1018, 12, 46, 20, 0, 3, juce::Colour(0xFF4CC384));
        addLed(*rawPage, revBits, "8b",  1018, 34, 46, 20, 1, 3, juce::Colour(0xFFD9953B));
        addLed(*rawPage, revBits, "FLT", 1018, 56, 46, 20, 2, 3, juce::Colour(0xFF5FA8E8));

        // 4 x 8 Hardware Register Hex Matrix (1F801DC0h .. 1F801DFEh)
        constexpr int startX = 20;
        constexpr int startY = 104;
        constexpr int cellW = 130;
        constexpr int cellH = 122;

        for (size_t i = 0; i < 32; ++i)
        {
            const auto& meta = kMatrixMeta[i];
            const int row = static_cast<int>(i / 8);
            const int col = static_cast<int>(i % 8);
            const int cx = startX + col * cellW;
            const int cy = startY + row * cellH;
            const int slot = static_cast<int>(i) + 3;

            const Knob kStyle = meta.isSignedVol
                ? Knob::PointerBrown
                : (meta.name[0] == 'd' ? Knob::PointerBlue : Knob::PointerIvory);

            addKnob(*rawPage, meta.param, juce::String(meta.name),
                    cx + 12, cy + 20, 106, 94, kStyle,
                    [this, slot, isSigned = meta.isSignedVol, pIdx = meta.param](float)
                    {
                        const int v = proc.pRegs[static_cast<size_t>(slot)]->get();
                        if (isSigned) return formatHex16(v) + " " + formatSignedPct(v);
                        if (pIdx == reg_dAPF1 || pIdx == reg_dAPF2) return formatApfDelay(v);
                        return formatHex16(v);
                    },
                    juce::String("1F80") + meta.port + " · " + meta.name + " — " + meta.desc);
        }
    }

    void paintMainPage(juce::Graphics& g)
    {
        drawModuleBox(g, { 14,   4, 248, 294 }, "ADPCM & PITCH · VxPITCH / PMON");
        drawModuleBox(g, { 14, 308, 248, 286 }, "NOISE GEN · 1F801D94h / SPUCNT");
        drawModuleBox(g, { 272,  4, 254, 590 }, "ENV & SWEEP · 1F801C08h");
        drawModuleBox(g, { 536,  4, 334, 590 }, "SPU REVERB CORE · 1F801DC0h");
        drawModuleBox(g, { 880,  4, 186, 590 }, "I/O · OUTPUT");

        // Recessed readout: VxPitch
        const juce::Rectangle<float> pitchBox(24.0f, 266.0f, 224.0f, 22.0f);
        g.setColour(juce::Colour(0xFF0C0E10));
        g.fillRoundedRectangle(pitchBox, 3.0f);
        g.setColour(juce::Colour(0xFF9AD8B0));
        g.setFont(hardware().makeMediumFont(9.5f));
        g.drawText("CLOCK: " + formatVxPitch(proc.pVxPitch->get())
                   + (proc.pGaussOn->get() ? "  [GAUSS]" : "  [RAW]"),
                   pitchBox.toNearestInt(), juce::Justification::centred, false);

        // Recessed readout: Noise LFSR freq
        const juce::Rectangle<float> noiseBox(24.0f, 570.0f, 224.0f, 18.0f);
        g.setColour(juce::Colour(0xFF0C0E10));
        g.fillRoundedRectangle(noiseBox, 3.0f);
        const int effStep = proc.pNoiseExt->get() ? proc.pNoiseStep->get() : juce::jlimit(4, 7, proc.pNoiseStep->get());
        const double hz = estimateNoiseHz(proc.pNoiseShift->get(), effStep);
        g.setColour(juce::Colour(0xFF9AD8B0));
        g.setFont(hardware().makeMediumFont(8.8f));
        g.drawText(juce::String::formatted("LFSR ~%.0f Hz  (%s)",
                                           hz, proc.pNoiseToRev->get() ? "-> REV" : "-> DRY+REV"),
                   noiseBox.toNearestInt(), juce::Justification::centred, false);

        // Sweep divider & Input Gate indicator lamp
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.70f));
        g.drawHorizontalLine(426, 282.0f, 516.0f);
        g.setColour(juce::Colour(0xFFE8E3D9));
        g.setFont(hardware().makeBoldFont(9.0f));
        g.drawText("GATE", 452, 472, 54, 14, juce::Justification::centred, false);
        hardware().drawIndicatorLamp(g, { 471.0f, 490.0f, 16.0f, 16.0f },
                                     proc.gateLit.load(std::memory_order_relaxed),
                                     juce::Colour(0xFF4CC384));

        // Output peak/limiter lamp next to VU meter (fires at >= -0.9 dBFS pre-limiter or near ceiling)
        g.setColour(juce::Colour(0xFFE8E3D9));
        g.setFont(hardware().makeBoldFont(7.8f));
        g.drawText("LIM", 1014, 129, 24, 13, juce::Justification::centredRight, false);
        hardware().drawIndicatorLamp(g, { 1039.0f, 129.0f, 13.0f, 13.0f },
                                     proc.peakFlag.load(std::memory_order_relaxed) > 0.5f,
                                     juce::Colour(0xFFE44C35));

        // Mini hint inside bottom of Reverb Core
        g.setColour(juce::Colour(0xFFBFB9AC));
        g.setFont(hardware().makeMediumFont(8.4f));
        g.drawText("Switch to RAW REGS above for all 35 hex registers",
                   544, 578, 318, 12, juce::Justification::centred, false);
    }

    void paintRawPage(juce::Graphics& g)
    {
        drawModuleBox(g, { 14, 0, 1052, 86 }, "GLOBAL SPU REVERB REGISTERS & WORK AREA");
        drawModuleBox(g, { 14, 92, 1052, 502 }, "FULL REGISTER MATRIX · 1F801DC0h – 1F801DFEh");

        constexpr int startX = 20;
        constexpr int startY = 104;
        constexpr int cellW = 130;
        constexpr int cellH = 122;

        for (size_t i = 0; i < 32; ++i)
        {
            const auto& meta = kMatrixMeta[i];
            const int row = static_cast<int>(i / 8);
            const int col = static_cast<int>(i % 8);
            const juce::Rectangle<float> cell(
                static_cast<float>(startX + col * cellW + 3),
                static_cast<float>(startY + row * cellH + 14),
                static_cast<float>(cellW - 6),
                static_cast<float>(cellH - 12));

            g.setColour(juce::Colour(0xFF21201C));
            g.fillRoundedRectangle(cell, 3.0f);
            g.setColour(juce::Colour(0xFF47453F));
            g.drawRoundedRectangle(cell.reduced(0.5f), 3.0f, 0.8f);

            g.setColour(meta.isSignedVol ? juce::Colour(0xFFE5AE7E)
                                         : (meta.name[0] == 'd' ? juce::Colour(0xFF8ABCEB)
                                                                : juce::Colour(0xFFCAC5B9)));
            g.setFont(hardware().makeBoldFont(8.5f));
            g.drawText(juce::String("1F80") + meta.port,
                       static_cast<int>(cell.getX() + 4.0f),
                       static_cast<int>(cell.getY() + 2.0f),
                       static_cast<int>(cell.getWidth() - 8.0f),
                       12, juce::Justification::centred, false);
        }
    }

    PluginProcessor& proc;
    bool showRawPage = false;
    int clearFlashTicks = 0;
    juce::String statusText { "PS1 SPU clean-room engine · Hall loaded · Hover any control for DSP description" };

    std::vector<std::unique_ptr<LedBtn>> topButtons;
    std::unique_ptr<PagePanel> mainPage;
    std::unique_ptr<PagePanel> rawPage;
    std::vector<std::unique_ptr<KnobWidget>> knobs;
    std::vector<std::unique_ptr<LedBtn>> leds;
    std::unique_ptr<MixFader> mixFader;
    std::unique_ptr<AdsrWidget> adsrWidget;
    std::unique_ptr<RamMapWidget> mainRamMap;
    std::unique_ptr<RamMapWidget> rawRamMap;
    std::unique_ptr<VuMeterWidget> vuMeter;
};

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
