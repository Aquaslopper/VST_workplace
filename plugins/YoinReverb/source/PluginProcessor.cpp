#include "PluginProcessor.h"
#include "YoinReverbEditor.h"
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kRefSampleRate = 44100.0;
constexpr double kOutputSafetyClamp = 2.0;    // +6 dBFS hard guard (AGENTS.md §7)
constexpr double kFeedbackStateClamp = 2.0;   // Recursive filter/ring ceiling (DSP_RULES.md §4)
constexpr double kMaxInputMagnitude = 16.0;   // Hostile finite input bound before DSP
constexpr double kMaxPreDelayMs = 250.0;
constexpr double kMinDecaySeconds = 0.20;
constexpr double kMaxDecaySeconds = 12.00;
constexpr double kMinSizeScale = 0.50;
constexpr double kMaxSizeScale = 2.00;
constexpr double kMaxDiffuserGain = 0.68;     // Non-ringing Schroeder all-pass bound
constexpr double kMaxModExcursionMs = 3.50;   // Base modulation excursion at 100%
constexpr double kMinModRateHz = 0.05;
constexpr double kMaxModRateHz = 3.00;
constexpr double kDcBlockerHz = 15.0;         // In-loop 1st-order HPF DC blocker (DSP_RULES.md §3)
constexpr double kLowShelfHz = 380.0;
constexpr double kMidContourHz = 1200.0;
constexpr double kMidContourQ = 0.71;         // Butterworth 1/sqrt(2)
constexpr double kHighDampBrightHz = 15000.0;
constexpr double kHighDampDarkHz = 1800.0;
constexpr double kLowDampMaxCutDb = -18.0;
constexpr double kMidDampMaxCutDb = -3.5;
constexpr double kSoftClipCeilClean = 0.50;   // -6 dBFS ceiling at 0% harmonics (DSP_RULES.md §2)
constexpr double kSoftClipCeilWarm = 0.42;    // -7.5 dBFS ceiling at 100% harmonics (DSP_RULES.md §2)
constexpr double kMaxCardDelayScale = 1.40;
constexpr double kMaxCardLineRatio = 1.28;
constexpr double kMaxCardModMult = 1.80;
constexpr int kCoefUpdateInterval = 16;
constexpr int kMeterUpdateInterval = 512;
constexpr double kInjectNorm = 0.35355339059327379; // 1 / sqrt(8), preserves energy across stereo -> 16 lines
constexpr double kReadoutNorm = 0.35355339059327379; // 1 / sqrt(8), balanced stereo readout

// 16 mutually prime base delay lengths at 44.1 kHz (13.45 ms .. 107.1 ms)
constexpr std::array<int, PluginProcessor::kNumFdnLines> kFdnBasePrimes = {
    593, 719, 863, 1013, 1187, 1367, 1579, 1811,
    2069, 2347, 2657, 2999, 3371, 3779, 4229, 4723
};

// Decorrelated prime lengths for stereo 4-stage nested Schroeder all-pass diffusers (at 44.1 kHz)
constexpr std::array<int, PluginProcessor::kNumDiffuserStages * 2> kDiffuserPrimes = {
    113, 199, 313, 449, // Left channel
    127, 211, 331, 467  // Right channel
};

// Asynchronous drifting LFO rate multipliers & golden-ratio secondary curve
constexpr std::array<double, PluginProcessor::kNumFdnLines> kLfoRateMult = {
    0.63, 0.71, 0.79, 0.85, 0.91, 0.97, 1.03, 1.09,
    1.13, 1.19, 1.23, 1.29, 1.33, 1.37, 1.39, 1.41
};
constexpr double kGoldenRatioInv = 0.6180339887498949;

// Deterministic cross-channel pairing for the lossless 2D Givens orthogonal rotations
constexpr std::array<int, PluginProcessor::kNumFdnLines> kPermIdx = {
    5, 12, 2, 15, 8, 1, 14, 7, 11, 4, 13, 0, 9, 6, 3, 10
};

// Readout polarity pairs for decorrelated stereo projection from the 16 FDN channels
constexpr std::array<double, PluginProcessor::kNumFdnLines> kReadoutSignL = {
     1.0,  0.0, -1.0,  0.0,  1.0,  0.0,  1.0,  0.0,
    -1.0,  0.0,  1.0,  0.0, -1.0,  0.0, -1.0,  0.0
};
constexpr std::array<double, PluginProcessor::kNumFdnLines> kReadoutSignR = {
     0.0,  1.0,  0.0, -1.0,  0.0, -1.0,  0.0,  1.0,
     0.0,  1.0,  0.0,  1.0,  0.0, -1.0,  0.0, -1.0
};

// 24-tap unevenly spaced early-reflection lattice (first- and second-order acoustic bounces)
struct EarlyTapSpec
{
    double delayMs;
    double gain;
    double itdMs;   // Positive = reaches L earlier, negative = reaches R earlier
    double panL;    // Spatial weight L
    double panR;    // Spatial weight R
    bool shadowed;  // True for second-order / opposite-ear damped reflections
};

// L1 sum of |gain * panL| and |gain * panR| strictly <= 0.88 so ER cannot boost energy
constexpr std::array<EarlyTapSpec, PluginProcessor::kNumEarlyTaps> kEarlyTaps = {{
    {  3.7,  0.095,  0.14, 0.90, 0.35, false },
    {  5.9, -0.088, -0.22, 0.30, 0.92, false },
    {  8.3,  0.082,  0.08, 0.72, 0.65, false },
    { 11.1, -0.078, -0.31, 0.25, 0.95, true  },
    { 13.9,  0.074,  0.38, 0.94, 0.28, true  },
    { 17.3, -0.068, -0.17, 0.45, 0.82, false },
    { 20.8,  0.065,  0.26, 0.85, 0.40, true  },
    { 24.4, -0.062, -0.41, 0.20, 0.96, true  },
    { 28.7,  0.058,  0.11, 0.68, 0.70, false },
    { 32.9, -0.055, -0.28, 0.35, 0.88, true  },
    { 37.6,  0.052,  0.35, 0.92, 0.32, true  },
    { 42.1, -0.049, -0.19, 0.48, 0.80, true  },
    { 47.3,  0.046,  0.24, 0.80, 0.46, true  },
    { 52.8, -0.043, -0.36, 0.28, 0.90, true  },
    { 58.9,  0.040,  0.15, 0.75, 0.58, true  },
    { 64.7, -0.038, -0.29, 0.32, 0.88, true  },
    { 71.2,  0.035,  0.42, 0.90, 0.30, true  },
    { 77.9, -0.033, -0.12, 0.55, 0.72, true  },
    { 84.3,  0.030,  0.21, 0.82, 0.44, true  },
    { 91.7, -0.028, -0.33, 0.26, 0.92, true  },
    { 98.4,  0.026,  0.29, 0.86, 0.38, true  },
    {105.9, -0.024, -0.16, 0.42, 0.84, true  },
    {112.7,  0.022,  0.37, 0.88, 0.36, true  },
    {119.3, -0.020, -0.25, 0.38, 0.86, true  }
}};

juce::StringArray makeCardNames()
{
    return {
        "Jan - Matsu (Pine)",
        "Feb - Ume (Plum)",
        "Mar - Sakura (Cherry)",
        "Apr - Fuji (Wisteria)",
        "May - Ayame (Iris)",
        "Jun - Botan (Peony)",
        "Jul - Hagi (Bush Clover)",
        "Aug - Susuki (Pampas)",
        "Sep - Kiku (Chrysanthemum)",
        "Oct - Momiji (Maple)",
        "Nov - Yanagi (Willow)",
        "Dec - Kiri (Paulownia)"
    };
}

juce::NormalisableRange<float> makeSkewedRange(float start, float end, float interval, float centre)
{
    juce::NormalisableRange<float> range(start, end, interval);
    range.setSkewForCentre(centre);
    return range;
}

double parseUnitFloat(const juce::String& text, double minVal, double maxVal)
{
    juce::String cleaned = text.trim();
    cleaned = cleaned.replace("ms", "", true)
                     .replace("hz", "", true)
                     .replace("s", "", true)
                     .replace("%", "", true)
                     .trim();
    const double parsed = cleaned.getDoubleValue();
    return juce::jlimit(minVal, maxVal, parsed);
}

juce::AudioParameterFloat* makePercentParam(const char* id, const char* name, float defaultPct)
{
    auto attrs = juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " %"; })
        .withValueFromStringFunction([](const juce::String& s) { return static_cast<float>(parseUnitFloat(s, 0.0, 100.0)); });

    return new juce::AudioParameterFloat(
        juce::ParameterID(id, 1),
        name,
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
        defaultPct,
        attrs);
}
} // namespace

//==============================================================================
double PluginProcessor::sanitizeFinite(double v, double limit) noexcept
{
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    if ((bits & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL)
        return 0.0;
    if (v > limit)  return limit;
    if (v < -limit) return -limit;
    return v;
}

double PluginProcessor::clampState(double v) noexcept
{
    return sanitizeFinite(v, kFeedbackStateClamp);
}

//==============================================================================
double PluginProcessor::CubicDelayLine::readCubicClamped(double delaySamples) const noexcept
{
    if (mask <= 0)
        return 0.0;

    const double minDelay = 2.0;
    const double maxDelay = static_cast<double>(mask - 3);
    const double clampedDelay = (delaySamples < minDelay)
        ? minDelay
        : ((delaySamples > maxDelay) ? maxDelay : delaySamples);

    const int delayInt = static_cast<int>(clampedDelay);
    const double frac = clampedDelay - static_cast<double>(delayInt);

    // Called BEFORE push(), so writePos - 1 is x[n - 1] and base is x[n - delayInt]
    const int base = (writePos - delayInt) & mask;
    const double s0 = buffer[static_cast<size_t>((base + 1) & mask)];
    const double s1 = buffer[static_cast<size_t>(base)];
    const double s2 = buffer[static_cast<size_t>((base - 1) & mask)];
    const double s3 = buffer[static_cast<size_t>((base - 2) & mask)];

    const double tm1 = frac + 1.0;
    const double t0 = frac;
    const double t1 = frac - 1.0;
    const double t2 = frac - 2.0;

    const double c0 = (-t0 * t1 * t2) * (1.0 / 6.0);
    const double c1 = (tm1 * t1 * t2) * 0.5;
    const double c2 = (-tm1 * t0 * t2) * 0.5;
    const double c3 = (tm1 * t0 * t1) * (1.0 / 6.0);

    double y = c0 * s0 + c1 * s1 + c2 * s2 + c3 * s3;

    // Monotonic bracket clamp guarantees zero interpolation overshoot (DSP_RULES.md §5)
    const double lo = (s1 < s2) ? s1 : s2;
    const double hi = (s1 > s2) ? s1 : s2;
    if (y < lo) y = lo;
    if (y > hi) y = hi;

    return sanitizeFinite(y, kFeedbackStateClamp);
}

//==============================================================================
double PluginProcessor::DcBlocker::process(double x, double poleR, double normGain) noexcept
{
    const double y = normGain * (x - xPrev) + poleR * yPrev;
    xPrev = clampState(x);
    yPrev = clampState(y);
    return yPrev;
}

double PluginProcessor::OnePoleTpt::processLowpass(double x, double gNorm) noexcept
{
    const double v = (x - state) * gNorm;
    const double lp = v + state;
    state = clampState(lp + v);
    return sanitizeFinite(lp, kFeedbackStateClamp);
}

double PluginProcessor::OnePoleTpt::processLowShelfCut(double x, double gNorm, double lowGain) noexcept
{
    const double v = (x - state) * gNorm;
    const double lp = v + state;
    state = clampState(lp + v);
    const double hp = x - lp;
    return sanitizeFinite(hp + lowGain * lp, kFeedbackStateClamp);
}

double PluginProcessor::MidDipTpt::process(double x, double a1, double a2, double a3, double kDamp, double depth) noexcept
{
    const double v3 = x - ic2;
    const double v1 = a1 * ic1 + a2 * v3;
    const double v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = clampState(2.0 * v1 - ic1);
    ic2 = clampState(2.0 * v2 - ic2);
    // kDamp * v1 is normalized bandpass (peak gain 1.0, 0 deg phase at fc), so y <= 0 dB for all w
    const double bpNorm = kDamp * v1;
    return sanitizeFinite(x - depth * bpNorm, kFeedbackStateClamp);
}

//==============================================================================
double PluginProcessor::mineralPigmentClip(double x, double ceiling, double harmonicsAmt) noexcept
{
    const double safeCeil = (ceiling > 0.25) ? ceiling : 0.25;
    const double h = juce::jlimit(0.0, 1.0, harmonicsAmt);

    // Linear (0.000 dB loss) below the soft-knee threshold so quiet, mid-level, and
    // card-sculpted FDN tails pass through uncrushed; C^1 tanh saturation only near
    // the static ceiling strictly guarantees f(0) = 0, 0 < f'(x) <= 1.0, |f(x)| <= |x|,
    // and |f(x)| < safeCeil <= 0.50. Harmonics gently lowers only the positive knee
    // for warm even-order mineral pigment sheen on hot transients.
    const double kneeNeg = safeCeil * 0.72;
    const double kneePos = safeCeil * (0.72 - 0.20 * h);

    if (x > kneePos)
    {
        const double r = safeCeil - kneePos;
        return kneePos + r * std::tanh((x - kneePos) / r);
    }
    if (x < -kneeNeg)
    {
        const double r = safeCeil - kneeNeg;
        return -kneeNeg - r * std::tanh((-x - kneeNeg) / r);
    }
    return x;
}

void PluginProcessor::fwht16(std::array<double, kNumFdnLines>& v) noexcept
{
    for (int step = 1; step < kNumFdnLines; step <<= 1)
    {
        for (int i = 0; i < kNumFdnLines; i += (step << 1))
        {
            for (int j = 0; j < step; ++j)
            {
                const double a = v[static_cast<size_t>(i + j)];
                const double b = v[static_cast<size_t>(i + j + step)];
                v[static_cast<size_t>(i + j)] = a + b;
                v[static_cast<size_t>(i + j + step)] = a - b;
            }
        }
    }
    for (auto& s : v)
        s *= 0.25; // 1 / sqrt(16) -> strictly orthogonal / unitary
}

//==============================================================================
const PluginProcessor::CardProfile& PluginProcessor::getCardProfile(int index) noexcept
{
    static const std::array<CardProfile, kNumCards> kCards = {{
        // 0: Jan · Matsu (Pine) — crisp winter eaves, crystalline, tightened FDN
        { 0.72, -0.28, 0.66, 0.52, -0.28,  0.08, 0.40, 0.00,
          { 0.84, 1.04, 0.80, 1.10, 0.88, 1.02, 0.82, 1.08, 0.86, 1.06, 0.79, 1.12, 0.90, 1.03, 0.83, 1.00 } },
        // 1: Feb · Ume (Plum) — brisk courtyard, delicate bloom
        { 0.80, -0.18, 0.76, 0.74, -0.18,  0.02, 0.58, 0.12,
          { 0.92, 0.87, 1.08, 0.96, 1.14, 0.85, 1.03, 0.90, 1.10, 0.82, 1.05, 0.94, 1.16, 0.84, 1.00, 0.93 } },
        // 2: Mar · Sakura (Cherry) — airy spring hall, gentle shimmer
        { 0.92, -0.06, 0.94, 1.08, -0.14, -0.08, 1.00, 0.25,
          { 1.05, 0.91, 1.11, 0.95, 0.85, 1.18, 0.98, 1.07, 0.89, 1.13, 0.93, 1.02, 0.87, 1.15, 1.00, 0.96 } },
        // 3: Apr · Fuji (Wisteria) — hanging canopy, fluid diffusion
        { 0.98,  0.12, 1.04, 1.22,  0.00, -0.06, 1.18, 0.35,
          { 1.12, 0.94, 1.02, 0.86, 1.18, 0.90, 1.09, 0.82, 1.06, 0.97, 1.20, 0.88, 1.04, 0.93, 1.15, 0.84 } },
        // 4: May · Ayame (Iris) — clear garden pond, poised focus
        { 0.86, -0.22, 0.86, 0.86, -0.22,  0.12, 0.72, 0.45,
          { 0.83, 1.10, 0.90, 1.05, 0.79, 1.15, 0.95, 1.07, 0.86, 1.12, 0.92, 1.02, 0.81, 1.18, 0.88, 1.00 } },
        // 5: Jun · Botan (Peony) — lush interior chamber, warm mid
        { 0.94,  0.10, 0.98, 1.14,  0.10, -0.12, 0.88, 0.55,
          { 1.00, 1.14, 0.88, 1.07, 0.96, 0.82, 1.18, 0.98, 1.10, 0.86, 1.04, 0.91, 1.12, 0.80, 1.02, 1.06 } },
        // 6: Jul · Hagi (Bush Clover) — soft dusk thicket, velvety rolloff
        { 1.08,  0.22, 1.10, 1.18,  0.18,  0.00, 1.22, 0.62,
          { 1.10, 0.92, 1.20, 0.86, 1.02, 1.13, 0.84, 1.05, 0.95, 1.16, 0.88, 1.08, 0.98, 1.19, 0.82, 1.11 } },
        // 7: Aug · Susuki (Pampas Grass) — vast moonlit field, expansive tail
        { 1.38,  0.14, 1.36, 1.30,  0.04, -0.14, 1.42, 0.75,
          { 1.16, 0.90, 1.22, 0.97, 1.10, 0.86, 1.19, 1.04, 1.24, 0.88, 1.13, 1.00, 1.21, 0.84, 1.15, 1.02 } },
        // 8: Sep · Kiku (Chrysanthemum) — golden temple sanctuary, balanced
        { 1.02,  0.00, 1.05, 1.02, -0.06, -0.02, 0.80, 0.82,
          { 1.00, 1.03, 0.97, 1.05, 0.95, 1.06, 0.94, 1.02, 0.98, 1.04, 0.96, 1.00, 1.02, 0.98, 1.04, 0.95 } },
        // 9: Oct · Momiji (Maple) — tight autumn courtyard, crisp dry stone ER
        { 0.94, -0.32, 0.86, 0.62, -0.02,  0.04, 0.66, 0.88,
          { 0.80, 0.95, 1.12, 0.83, 1.08, 0.90, 1.16, 0.81, 1.04, 0.92, 1.10, 0.85, 1.14, 0.87, 1.02, 0.94 } },
        // 10: Nov · Yanagi (Willow in Rain) — wide wash, weeping drift, heavy darkening
        { 1.26,  0.34, 1.26, 1.38,  0.34,  0.04, 1.80, 0.95,
          { 1.14, 0.82, 1.25, 0.88, 1.19, 0.79, 1.23, 0.86, 1.16, 0.84, 1.26, 0.90, 1.18, 0.80, 1.21, 0.93 } },
        // 11: Dec · Kiri (Paulownia) — pale winter chamber, hushed indigo
        { 1.10,  0.24, 1.16, 0.98,  0.18,  0.04, 1.08, 1.00,
          { 0.88, 1.18, 0.83, 1.13, 0.96, 1.22, 0.85, 1.09, 0.92, 1.16, 0.80, 1.11, 0.90, 1.20, 0.86, 1.06 } }
    }};

    const int safeIdx = juce::jlimit(0, kNumCards - 1, index);
    return kCards[static_cast<size_t>(safeIdx)];
}

const juce::String& PluginProcessor::getCardDisplayName(int index)
{
    static const juce::StringArray kNames = makeCardNames();
    return kNames[juce::jlimit(0, kNumCards - 1, index)];
}

const juce::String& PluginProcessor::getCardDescription(int index)
{
    static const juce::StringArray kDescriptions = {
        "Crisp winter eaves & crane wings - tightened delay lattice, crystalline early reflections, open bright air.",
        "First plum blossoms in a brisk courtyard - light diffusion with a delicate, poised spring bloom.",
        "Drifting petals across a timber hall - airy early reflections, gentle shimmer, soft-edged mist.",
        "Hanging wisteria canopy - fluid braided diffusion swaying softly around warm harmonic mids.",
        "Clear iris pond between stone steps - focused, taut reflections with a poised, sunlit upper edge.",
        "Velvet peony chamber in full bloom - plush diffusion, warm mid-body resonance, deep lacquer stillness.",
        "Bush clover in evening breeze - soft dusk contours, gentle wandering drift, velvety high rolloff.",
        "Full moon over silver pampas grass - expansive horizon, lush mist, luminous drifting late tail.",
        "Golden temple sanctuary at equinox - serene symmetry, balanced warmth, clear lingering breath.",
        "Autumn maple courtyard - dry, crisp stone reflections framed by tight timber walls and amber tone.",
        "Weeping willow in steady rain - wide soaking diffusers, deeper tremor, dark rain-soaked twilight tail.",
        "Pale winter paulownia hall - hushed indigo stillness, softened edges, quiet resting decay."
    };
    return kDescriptions[juce::jlimit(0, kNumCards - 1, index)];
}

int PluginProcessor::getFdnScatterPair(int channel) noexcept
{
    if (channel < 0 || channel >= kNumFdnLines)
        return 0;
    return kPermIdx[static_cast<size_t>(channel)];
}

PluginProcessor::CardTopologySnapshot PluginProcessor::getCardTopologySnapshot() const noexcept
{
    const int idxA = cardAParam != nullptr ? cardAParam->getIndex() : 0;
    const int idxB = cardBParam != nullptr ? cardBParam->getIndex() : 7;
    const double morph = cardMorphParam != nullptr ? juce::jlimit(0.0, 1.0, static_cast<double>(cardMorphParam->get()) * 0.01) : 0.0;
    const auto& cardA = getCardProfile(idxA);
    const auto& cardB = getCardProfile(idxB);
    const auto lerp = [morph](double a, double b) noexcept { return a + (b - a) * morph; };

    CardTopologySnapshot snap;
    snap.delayScale     = lerp(cardA.delayScale,     cardB.delayScale);
    snap.matrixMix      = lerp(cardA.matrixMix,      cardB.matrixMix);
    snap.washMult       = lerp(cardA.washMult,       cardB.washMult);
    snap.erScale        = lerp(cardA.erScale,        cardB.erScale);
    snap.dampHighOffset = lerp(cardA.dampHighOffset, cardB.dampHighOffset);
    snap.dampLowOffset  = lerp(cardA.dampLowOffset,  cardB.dampLowOffset);
    snap.modDepthMult   = lerp(cardA.modDepthMult,   cardB.modDepthMult);
    for (int i = 0; i < kNumFdnLines; ++i)
        snap.lineRatios[static_cast<size_t>(i)] = lerp(cardA.lineRatios[static_cast<size_t>(i)],
                                                       cardB.lineRatios[static_cast<size_t>(i)]);
    return snap;
}

//==============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& e : fdnEnergy)
        e.store(0.0f, std::memory_order_relaxed);

    // Stage I: Registration Notch
    auto registrationGroup = std::make_unique<juce::AudioProcessorParameterGroup>("registration", "I. Registration", "|");
    preDelayParam = new juce::AudioParameterFloat(
        juce::ParameterID("predelay", 1),
        "Pre-Delay",
        makeSkewedRange(0.0f, static_cast<float>(kMaxPreDelayMs), 0.1f, 40.0f),
        20.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("ms")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " ms"; })
            .withValueFromStringFunction([](const juce::String& s) { return static_cast<float>(parseUnitFloat(s, 0.0, kMaxPreDelayMs)); }));
    earlyLevelParam = makePercentParam("earlyLevel", "Early Level", 50.0f);
    earlyEdgeParam  = makePercentParam("earlyEdge", "Edge / Soft", 40.0f);
    registrationGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(preDelayParam));
    registrationGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(earlyLevelParam));
    registrationGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(earlyEdgeParam));
    addParameterGroup(std::move(registrationGroup));

    // Stage II: Bokashi in Code
    auto bokashiGroup = std::make_unique<juce::AudioProcessorParameterGroup>("bokashi", "II. Bokashi", "|");
    washParam = makePercentParam("wash", "Wash", 65.0f);
    decayParam = new juce::AudioParameterFloat(
        juce::ParameterID("decay", 1),
        "Decay",
        makeSkewedRange(static_cast<float>(kMinDecaySeconds), static_cast<float>(kMaxDecaySeconds), 0.01f, 2.20f),
        2.80f,
        juce::AudioParameterFloatAttributes()
            .withLabel("s")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " s"; })
            .withValueFromStringFunction([](const juce::String& s) { return static_cast<float>(parseUnitFloat(s, kMinDecaySeconds, kMaxDecaySeconds)); }));
    sizeParam = new juce::AudioParameterFloat(
        juce::ParameterID("size", 1),
        "Size",
        juce::NormalisableRange<float>(50.0f, 200.0f, 0.1f),
        100.0f,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " %"; })
            .withValueFromStringFunction([](const juce::String& s) { return static_cast<float>(parseUnitFloat(s, 50.0, 200.0)); }));
    bokashiGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(washParam));
    bokashiGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(decayParam));
    bokashiGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(sizeParam));
    addParameterGroup(std::move(bokashiGroup));

    // Stage III: Absorbency of Paper
    auto absorbencyGroup = std::make_unique<juce::AudioProcessorParameterGroup>("absorbency", "III. Absorbency", "|");
    dampHighParam  = makePercentParam("dampHigh", "High Damping", 45.0f);
    dampMidParam   = makePercentParam("dampMid", "Mid Damping", 20.0f);
    dampLowParam   = makePercentParam("dampLow", "Low Damping", 30.0f);
    harmonicsParam = makePercentParam("harmonics", "Harmonics", 20.0f);
    modDepthParam  = makePercentParam("modDepth", "Mod Depth", 25.0f);
    modRateParam = new juce::AudioParameterFloat(
        juce::ParameterID("modRate", 1),
        "Mod Rate",
        makeSkewedRange(static_cast<float>(kMinModRateHz), static_cast<float>(kMaxModRateHz), 0.01f, 0.45f),
        0.45f,
        juce::AudioParameterFloatAttributes()
            .withLabel("Hz")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " Hz"; })
            .withValueFromStringFunction([](const juce::String& s) { return static_cast<float>(parseUnitFloat(s, kMinModRateHz, kMaxModRateHz)); }));
    dryParam = makePercentParam("dry", "Dry", 100.0f);
    wetParam = makePercentParam("wet", "Wet", 35.0f);
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dampHighParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dampMidParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dampLowParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(harmonicsParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(modDepthParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(modRateParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dryParam));
    absorbencyGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(wetParam));
    addParameterGroup(std::move(absorbencyGroup));

    // Stage IV: The Twelve Cards
    auto cardsGroup = std::make_unique<juce::AudioProcessorParameterGroup>("cards", "IV. Twelve Cards", "|");
    const auto cardChoices = makeCardNames();
    cardAParam = new juce::AudioParameterChoice(juce::ParameterID("cardA", 1), "Card A", cardChoices, 0);
    cardBParam = new juce::AudioParameterChoice(juce::ParameterID("cardB", 1), "Card B", cardChoices, 7);
    cardMorphParam = makePercentParam("cardMorph", "Card Morph", 0.0f);
    cardsGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(cardAParam));
    cardsGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(cardBParam));
    cardsGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(cardMorphParam));
    addParameterGroup(std::move(cardsGroup));

    resetAllState();
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }
bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const { return kMaxDecaySeconds + (kMaxPreDelayMs * 0.001) + 0.5; }
int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}
void PluginProcessor::changeProgramName(int index, const juce::String& newName) { juce::ignoreUnused(index, newName); }

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return outSet == layouts.getMainInputChannelSet();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

//==============================================================================
void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double safeRate = (sampleRate >= 8000.0 && sampleRate <= 384000.0) ? sampleRate : kRefSampleRate;
    currentSampleRate = safeRate;

    const auto safeBlock = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));

    // Stage I: Pre-delay (max 250 ms + margin)
    maxPreDelaySamples = static_cast<int>(std::ceil((kMaxPreDelayMs * 0.001) * safeRate)) + 16;
    preDelayLine.setMaximumDelayInSamples(maxPreDelaySamples);
    preDelayLine.prepare({ safeRate, safeBlock, 2u });

    // Stage I: 24-tap Early Reflections buffer (max tap 120 ms * max size 2.0 * max card ER 1.45 + ITD margin)
    maxEarlySamples = static_cast<int>(std::ceil(0.125 * kMaxSizeScale * 1.45 * safeRate + 0.002 * safeRate)) + 16;
    earlyBuffer.setMaximumDelayInSamples(maxEarlySamples);
    earlyBuffer.prepare({ safeRate, safeBlock, 2u });

    // Stage II: 8 nested Schroeder all-pass channels (4 L, 4 R)
    int maxDiffBase = 0;
    for (int d : kDiffuserPrimes)
        maxDiffBase = juce::jmax(maxDiffBase, d);
    maxDiffuserSamples = static_cast<int>(std::ceil((static_cast<double>(maxDiffBase) / kRefSampleRate) * kMaxSizeScale * safeRate)) + 16;
    diffuserLines.setMaximumDelayInSamples(maxDiffuserSamples);
    diffuserLines.prepare({ safeRate, safeBlock, static_cast<juce::uint32>(kNumDiffuserStages * 2) });

    // Stage II: 16-channel FDN cubic delay lines
    for (int i = 0; i < kNumFdnLines; ++i)
    {
        const double baseSeconds = static_cast<double>(kFdnBasePrimes[static_cast<size_t>(i)]) / kRefSampleRate;
        const double maxSeconds = baseSeconds * kMaxSizeScale * kMaxCardDelayScale * kMaxCardLineRatio
                                + (kMaxModExcursionMs * kMaxCardModMult * 0.001) + 0.005;
        const int maxSamples = static_cast<int>(std::ceil(maxSeconds * safeRate)) + 16;
        fdnLines[static_cast<size_t>(i)].prepare(maxSamples);
    }

    // Smoothing ramps (20 ms for controls, 40 ms for card topology morphing, ~25 ms glide for delay times)
    constexpr double kCtrlRampSec = 0.020;
    constexpr double kCardRampSec = 0.040;
    preDelayMsSmooth.reset(safeRate, kCtrlRampSec);
    earlyLevelSmooth.reset(safeRate, kCtrlRampSec);
    earlyEdgeSmooth.reset(safeRate, kCtrlRampSec);
    washSmooth.reset(safeRate, kCtrlRampSec);
    decaySecondsSmooth.reset(safeRate, kCtrlRampSec);
    sizeScaleSmooth.reset(safeRate, kCtrlRampSec);
    dampHighSmooth.reset(safeRate, kCtrlRampSec);
    dampMidSmooth.reset(safeRate, kCtrlRampSec);
    dampLowSmooth.reset(safeRate, kCtrlRampSec);
    harmonicsSmooth.reset(safeRate, kCtrlRampSec);
    modDepthSmooth.reset(safeRate, kCtrlRampSec);
    modRateSmooth.reset(safeRate, kCtrlRampSec);
    drySmooth.reset(safeRate, kCtrlRampSec);
    wetSmooth.reset(safeRate, kCtrlRampSec);

    cardErScaleSmooth.reset(safeRate, kCardRampSec);
    cardErEdgeSmooth.reset(safeRate, kCardRampSec);
    cardDelayScaleSmooth.reset(safeRate, kCardRampSec);
    cardWashMultSmooth.reset(safeRate, kCardRampSec);
    cardDampHighSmooth.reset(safeRate, kCardRampSec);
    cardDampLowSmooth.reset(safeRate, kCardRampSec);
    cardModMultSmooth.reset(safeRate, kCardRampSec);
    cardMatrixMixSmooth.reset(safeRate, kCardRampSec);
    for (auto& s : cardLineRatioSmooth)
        s.reset(safeRate, kCardRampSec);

    delayGlideCoef = 1.0 - std::exp(-1.0 / (0.025 * safeRate));

    // Normalized DC blocker constants (H(1)=0, |H(-1)|=1.0 strictly)
    dcPoleR = std::exp(-kTwoPi * kDcBlockerHz / safeRate);
    dcNormGain = 0.5 * (1.0 + dcPoleR);

    resetAllState();
    prepared = true;
}

void PluginProcessor::releaseResources()
{
    resetAllState();
}

void PluginProcessor::resetAllState() noexcept
{
    preDelayLine.reset();
    earlyBuffer.reset();
    diffuserLines.reset();

    for (auto& f : earlyShadowFiltersL) f.reset();
    for (auto& f : earlyShadowFiltersR) f.reset();
    for (auto& l : fdnLines) l.reset();
    for (auto& d : dcBlockers) d.reset();
    for (auto& f : lowDampFilters) f.reset();
    for (auto& f : midDampFilters) f.reset();
    for (auto& f : highDampFilters) f.reset();

    for (int i = 0; i < kNumFdnLines; ++i)
    {
        // Deterministic spread of starting phases across [0, 2pi) for asynchronous drift
        lfoPhaseA[static_cast<size_t>(i)] = (kTwoPi * static_cast<double>(i)) / static_cast<double>(kNumFdnLines);
        lfoPhaseB[static_cast<size_t>(i)] = std::fmod(lfoPhaseA[static_cast<size_t>(i)] * 1.7320508 + 1.1, kTwoPi);
        fdnEnergyAccum[static_cast<size_t>(i)] = 0.0;
        fdnEnergy[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
    }

    coefCountdown = 0;
    meterCountdown = kMeterUpdateInterval;
    updateTargetsFromParams(true);
    snapNextBlock.store(true, std::memory_order_relaxed);
    updateFilterCoefficients();
}

void PluginProcessor::updateTargetsFromParams(bool snap) noexcept
{
    const auto setVal = [snap](Smoothed& s, double v) noexcept
    {
        if (snap) s.setCurrentAndTargetValue(v);
        else      s.setTargetValue(v);
    };

    const double preDelayMs = juce::jlimit(0.0, kMaxPreDelayMs, static_cast<double>(preDelayParam->get()));
    const double earlyLevel = juce::jlimit(0.0, 1.0, static_cast<double>(earlyLevelParam->get()) * 0.01);
    const double earlyEdge  = juce::jlimit(0.0, 1.0, static_cast<double>(earlyEdgeParam->get()) * 0.01);
    const double wash       = juce::jlimit(0.0, 1.0, static_cast<double>(washParam->get()) * 0.01);
    const double decaySec   = juce::jlimit(kMinDecaySeconds, kMaxDecaySeconds, static_cast<double>(decayParam->get()));
    const double sizeScale  = juce::jlimit(kMinSizeScale, kMaxSizeScale, static_cast<double>(sizeParam->get()) * 0.01);
    const double dampHigh   = juce::jlimit(0.0, 1.0, static_cast<double>(dampHighParam->get()) * 0.01);
    const double dampMid    = juce::jlimit(0.0, 1.0, static_cast<double>(dampMidParam->get()) * 0.01);
    const double dampLow    = juce::jlimit(0.0, 1.0, static_cast<double>(dampLowParam->get()) * 0.01);
    const double harmonics  = juce::jlimit(0.0, 1.0, static_cast<double>(harmonicsParam->get()) * 0.01);
    const double modDepth   = juce::jlimit(0.0, 1.0, static_cast<double>(modDepthParam->get()) * 0.01);
    const double modRate    = juce::jlimit(kMinModRateHz, kMaxModRateHz, static_cast<double>(modRateParam->get()));
    const double dry        = juce::jlimit(0.0, 1.0, static_cast<double>(dryParam->get()) * 0.01);
    const double wet        = juce::jlimit(0.0, 1.0, static_cast<double>(wetParam->get()) * 0.01);

    setVal(preDelayMsSmooth, preDelayMs);
    setVal(earlyLevelSmooth, earlyLevel);
    setVal(earlyEdgeSmooth, earlyEdge);
    setVal(washSmooth, wash);
    setVal(decaySecondsSmooth, decaySec);
    setVal(sizeScaleSmooth, sizeScale);
    setVal(dampHighSmooth, dampHigh);
    setVal(dampMidSmooth, dampMid);
    setVal(dampLowSmooth, dampLow);
    setVal(harmonicsSmooth, harmonics);
    setVal(modDepthSmooth, modDepth);
    setVal(modRateSmooth, modRate);
    setVal(drySmooth, dry);
    setVal(wetSmooth, wet);

    const auto& cardA = getCardProfile(cardAParam->getIndex());
    const auto& cardB = getCardProfile(cardBParam->getIndex());
    const double morph = juce::jlimit(0.0, 1.0, static_cast<double>(cardMorphParam->get()) * 0.01);
    const auto lerpCard = [morph](double a, double b) noexcept { return a + morph * (b - a); };

    setVal(cardErScaleSmooth,    lerpCard(cardA.erScale,        cardB.erScale));
    setVal(cardErEdgeSmooth,     lerpCard(cardA.erEdgeOffset,   cardB.erEdgeOffset));
    setVal(cardDelayScaleSmooth, lerpCard(cardA.delayScale,     cardB.delayScale));
    setVal(cardWashMultSmooth,   lerpCard(cardA.washMult,       cardB.washMult));
    setVal(cardDampHighSmooth,   lerpCard(cardA.dampHighOffset, cardB.dampHighOffset));
    setVal(cardDampLowSmooth,    lerpCard(cardA.dampLowOffset,  cardB.dampLowOffset));
    setVal(cardModMultSmooth,    lerpCard(cardA.modDepthMult,   cardB.modDepthMult));
    setVal(cardMatrixMixSmooth,  lerpCard(cardA.matrixMix,      cardB.matrixMix));
    for (int i = 0; i < kNumFdnLines; ++i)
        setVal(cardLineRatioSmooth[static_cast<size_t>(i)],
               lerpCard(cardA.lineRatios[static_cast<size_t>(i)], cardB.lineRatios[static_cast<size_t>(i)]));

    if (snap)
    {
        currentPreDelaySamples = (preDelayMs * 0.001) * currentSampleRate;
        currentSizeScale = sizeScale;
        snapNextBlock.store(false, std::memory_order_relaxed);
    }
}

void PluginProcessor::updateFilterCoefficients() noexcept
{
    const double maxCutoff = currentSampleRate * 0.45; // Strict Nyquist guard (AGENTS.md §7)
    const auto onePoleCoeff = [this, maxCutoff](double freqHz) noexcept
    {
        const double fc = juce::jlimit(20.0, maxCutoff, freqHz);
        const double g = std::tan(kPi * fc / currentSampleRate);
        return g / (1.0 + g);
    };

    const double effLow = juce::jlimit(0.0, 1.0, dampLowSmooth.getCurrentValue() + cardDampLowSmooth.getCurrentValue());
    const double effMid = juce::jlimit(0.0, 1.0, dampMidSmooth.getCurrentValue());
    const double effHigh = juce::jlimit(0.0, 1.0, dampHighSmooth.getCurrentValue() + cardDampHighSmooth.getCurrentValue());
    const double effEdge = juce::jlimit(0.0, 1.0, earlyEdgeSmooth.getCurrentValue() + cardErEdgeSmooth.getCurrentValue());

    // Low-shelf trim inside loop (0 dB flat at 0%, -18 dB/pass at 100% below 380 Hz)
    lowShelfG = onePoleCoeff(kLowShelfHz);
    lowShelfGain = (effLow <= 0.0) ? 1.0 : std::pow(10.0, (kLowDampMaxCutDb * effLow) / 20.0);

    // Mid-body TPT contour dip inside loop (0 dB flat at 0%, -3.5 dB at 100%)
    const double midFc = juce::jlimit(80.0, maxCutoff, kMidContourHz);
    const double midG = std::tan(kPi * midFc / currentSampleRate);
    midK = 1.0 / kMidContourQ;
    midA1 = 1.0 / (1.0 + midG * (midG + midK));
    midA2 = midG * midA1;
    midA3 = midG * midA2;
    const double midCutGain = (effMid <= 0.0) ? 1.0 : std::pow(10.0, (kMidDampMaxCutDb * effMid) / 20.0);
    midDepth = 1.0 - midCutGain;

    // High-frequency paper absorbency damping inside loop (15 kHz bright gampi -> 1.8 kHz kozo)
    const double highFc = kHighDampBrightHz * std::pow(kHighDampDarkHz / kHighDampBrightHz, effHigh);
    highDampG = onePoleCoeff(highFc);

    // Early reflections EDGE <-> SOFT shadowing (16 kHz crisp -> 1.6 kHz shadowed)
    const double erShadowFc = 16000.0 * std::pow(1600.0 / 16000.0, effEdge);
    const double erBrightFc = 18000.0 * std::pow(3600.0 / 18000.0, effEdge);
    erShadowG = onePoleCoeff(erShadowFc);
    erBrightG = onePoleCoeff(erBrightFc);

    // Update diffuser delay lengths smoothly in physical units
    const double sizeRatio = currentSizeScale / kRefSampleRate;
    const double maxDiffD = static_cast<double>(juce::jmax(1, maxDiffuserSamples - 2));
    for (int i = 0; i < kNumDiffuserStages * 2; ++i)
    {
        const double d = static_cast<double>(kDiffuserPrimes[static_cast<size_t>(i)]) * sizeRatio * currentSampleRate;
        diffuserDelaysSamples[static_cast<size_t>(i)] = juce::jlimit(2.0, maxDiffD, d);
    }
}

//==============================================================================
template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int totalIn = getTotalNumInputChannels();
    const int totalOut = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    for (int ch = totalIn; ch < totalOut; ++ch)
        buffer.clear(ch, 0, numSamples);

    if (numSamples <= 0 || !prepared)
        return;

    auto* outBus = getBus(false, 0);
    auto* inBus = getBus(true, 0);
    if (outBus == nullptr || inBus == nullptr || !outBus->isEnabled() || !inBus->isEnabled())
        return;

    auto mainOut = getBusBuffer(buffer, false, 0);
    auto mainIn = getBusBuffer(buffer, true, 0);
    const int inChans = mainIn.getNumChannels();
    const int outChans = mainOut.getNumChannels();
    if (inChans <= 0 || outChans <= 0)
        return;

    updateTargetsFromParams(snapNextBlock.exchange(false, std::memory_order_relaxed));

    const bool isMono = (outChans == 1);
    const auto* inL = mainIn.getReadPointer(0);
    const auto* inR = (inChans > 1) ? mainIn.getReadPointer(1) : inL;
    auto* outL = mainOut.getWritePointer(0);
    auto* outR = (outChans > 1) ? mainOut.getWritePointer(1) : nullptr;

    const double maxPreDelay = static_cast<double>(juce::jmax(1, maxPreDelaySamples - 2));
    const double maxEarlyDelay = static_cast<double>(juce::jmax(1, maxEarlySamples - 2));
    const double msToSamples = currentSampleRate * 0.001;
    const double rateToRef = currentSampleRate / kRefSampleRate;
    const double phaseIncBase = kTwoPi / currentSampleRate;
    const double meterDecay = 0.82;

    std::array<double, kNumFdnLines> fdnRead {};
    std::array<double, kNumFdnLines> scatterBase {};

    for (int n = 0; n < numSamples; ++n)
    {
        const double dryInL = sanitizeFinite(static_cast<double>(inL[n]), kMaxInputMagnitude);
        const double dryInR = sanitizeFinite(static_cast<double>(inR[n]), kMaxInputMagnitude);

        const double targetPreDelaySamples = preDelayMsSmooth.getNextValue() * msToSamples;
        const double earlyLevel = earlyLevelSmooth.getNextValue();
        earlyEdgeSmooth.getNextValue();
        const double washBase = washSmooth.getNextValue();
        const double decaySec = decaySecondsSmooth.getNextValue();
        const double targetSizeScale = sizeScaleSmooth.getNextValue();
        dampHighSmooth.getNextValue();
        dampMidSmooth.getNextValue();
        dampLowSmooth.getNextValue();
        const double harmonics = harmonicsSmooth.getNextValue();
        const double modDepth = modDepthSmooth.getNextValue();
        const double modRateHz = modRateSmooth.getNextValue();
        const double dryGain = drySmooth.getNextValue();
        const double wetGain = wetSmooth.getNextValue();

        const double cardErScale = cardErScaleSmooth.getNextValue();
        cardErEdgeSmooth.getNextValue();
        const double cardDelayScale = cardDelayScaleSmooth.getNextValue();
        const double cardWashMult = cardWashMultSmooth.getNextValue();
        cardDampHighSmooth.getNextValue();
        cardDampLowSmooth.getNextValue();
        const double cardModMult = cardModMultSmooth.getNextValue();
        const double matrixMix = juce::jlimit(0.0, 1.0, cardMatrixMixSmooth.getNextValue());

        std::array<double, kNumFdnLines> lineRatios {};
        for (int i = 0; i < kNumFdnLines; ++i)
            lineRatios[static_cast<size_t>(i)] = cardLineRatioSmooth[static_cast<size_t>(i)].getNextValue();

        // Smooth delay glides (1st-order LPF ~25 ms)
        currentPreDelaySamples += (targetPreDelaySamples - currentPreDelaySamples) * delayGlideCoef;
        currentSizeScale += (targetSizeScale - currentSizeScale) * delayGlideCoef;

        if (--coefCountdown <= 0)
        {
            updateFilterCoefficients();
            coefCountdown = kCoefUpdateInterval;
        }

        // Stage I: Pre-Delay (exact 0-delay branch when target and glide are effectively 0)
        double pdL = dryInL;
        double pdR = dryInR;
        if (targetPreDelaySamples <= 0.001 && currentPreDelaySamples <= 0.001)
        {
            preDelayLine.pushSample(0, dryInL);
            preDelayLine.pushSample(1, dryInR);
            (void) preDelayLine.popSample(0, 0.0, true);
            (void) preDelayLine.popSample(1, 0.0, true);
        }
        else
        {
            const double pdDelay = juce::jlimit(0.0, maxPreDelay, currentPreDelaySamples);
            preDelayLine.pushSample(0, dryInL);
            preDelayLine.pushSample(1, dryInR);
            pdL = preDelayLine.popSample(0, pdDelay, true);
            pdR = preDelayLine.popSample(1, pdDelay, true);
        }

        // Stage I: 24-Tap Early Reflections Lattice with ITD & gentle LP shadowing
        earlyBuffer.pushSample(0, pdL);
        earlyBuffer.pushSample(1, pdR);

        double erL = 0.0;
        double erR = 0.0;
        const double erTimeMult = currentSizeScale * cardErScale * msToSamples;
        for (int t = 0; t < kNumEarlyTaps; ++t)
        {
            const auto& tap = kEarlyTaps[static_cast<size_t>(t)];
            const bool advancePtr = (t == kNumEarlyTaps - 1);
            const double baseTapSamples = tap.delayMs * erTimeMult;
            const double itdSamples = tap.itdMs * msToSamples;

            const double dL = juce::jlimit(1.0, maxEarlyDelay, baseTapSamples - (itdSamples * 0.5));
            const double dR = juce::jlimit(1.0, maxEarlyDelay, baseTapSamples + (itdSamples * 0.5));

            const double rawL = earlyBuffer.popSample(0, dL, advancePtr);
            const double rawR = earlyBuffer.popSample(1, dR, advancePtr);

            const double filterG = tap.shadowed ? erShadowG : erBrightG;
            const double fL = earlyShadowFiltersL[static_cast<size_t>(t)].processLowpass(rawL, filterG);
            const double fR = earlyShadowFiltersR[static_cast<size_t>(t)].processLowpass(rawR, filterG);

            // Cross-feed slightly between ears for natural room posture
            const double tapMono = 0.5 * (fL + fR);
            erL += tap.gain * (fL * tap.panL + tapMono * (1.0 - tap.panL) * 0.25);
            erR += tap.gain * (fR * tap.panR + tapMono * (1.0 - tap.panR) * 0.25);
        }

        const double erScaleGain = (earlyLevel <= 0.0) ? 0.0 : earlyLevel;
        erL *= erScaleGain;
        erR *= erScaleGain;

        // Stage II: Nested Schroeder All-Pass Input Diffusers (4 stages per channel)
        const double effWash = juce::jlimit(0.0, kMaxDiffuserGain, 0.65 * washBase * cardWashMult);
        double diffL = pdL;
        double diffR = pdR;
        if (effWash > 1e-6)
        {
            for (int s = 0; s < kNumDiffuserStages; ++s)
            {
                const int chL = s;
                const int chR = kNumDiffuserStages + s;
                const double delayedL = diffuserLines.popSample(chL, diffuserDelaysSamples[static_cast<size_t>(chL)], true);
                const double outApL = -effWash * diffL + delayedL;
                const double wrL = clampState(diffL + effWash * delayedL);
                diffuserLines.pushSample(chL, wrL);
                diffL = sanitizeFinite(outApL, kFeedbackStateClamp);

                const double delayedR = diffuserLines.popSample(chR, diffuserDelaysSamples[static_cast<size_t>(chR)], true);
                const double outApR = -effWash * diffR + delayedR;
                const double wrR = clampState(diffR + effWash * delayedR);
                diffuserLines.pushSample(chR, wrR);
                diffR = sanitizeFinite(outApR, kFeedbackStateClamp);
            }
        }
        else
        {
            // Keep diffuser delay pointers advancing with clean dry signal for click-free bypass
            for (int s = 0; s < kNumDiffuserStages * 2; ++s)
            {
                (void) diffuserLines.popSample(s, diffuserDelaysSamples[static_cast<size_t>(s)], true);
                diffuserLines.pushSample(s, 0.0);
            }
        }

        // Stage II: 16-Channel FDN — Canonical per-sample feedback loop order (DSP_RULES.md §§1-5)
        const double clipCeiling = kSoftClipCeilClean + (kSoftClipCeilWarm - kSoftClipCeilClean) * harmonics;
        const double modExcursionSamples = (modDepth <= 0.0) ? 0.0 : (kMaxModExcursionMs * modDepth * cardModMult * msToSamples);
        const double phaseStepA = modRateHz * phaseIncBase;

        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);

            // Advance wandering asynchronous dual-sine LFO phase (persistent across blocks -> bar B1)
            const double rateMult = kLfoRateMult[idx];
            double pA = lfoPhaseA[idx] + phaseStepA * rateMult;
            double pB = lfoPhaseB[idx] + phaseStepA * rateMult * kGoldenRatioInv;
            if (pA >= kTwoPi) pA -= kTwoPi;
            if (pB >= kTwoPi) pB -= kTwoPi;
            lfoPhaseA[idx] = pA;
            lfoPhaseB[idx] = pB;

            const double lfoOffset = (modExcursionSamples <= 0.0)
                ? 0.0
                : (0.65 * std::sin(pA) + 0.35 * std::sin(pB)) * modExcursionSamples;

            const double baseSamples = static_cast<double>(kFdnBasePrimes[idx]) * rateToRef
                                     * currentSizeScale * cardDelayScale * lineRatios[idx];
            const double delaySamples = baseSamples + lfoOffset;

            // 1. Read from ring buffer (overshoot-clamped double cubic Lagrange-3rd)
            double s = fdnLines[idx].readCubicClamped(delaySamples);

            // Track per-channel energy for live UI visualization (decimated relaxed atomic store)
            const double absS = (s >= 0.0) ? s : -s;
            if (absS > fdnEnergyAccum[idx])
                fdnEnergyAccum[idx] = absS;

            // 2. Normalized 15 Hz DC blocker inside loop (H(1) = 0, |H(w)| <= 1.0)
            s = dcBlockers[idx].process(s, dcPoleR, dcNormGain);

            // 3. In-loop 3-band passive TPT damping network (Low -> Mid -> High, strictly <= 0 dB)
            s = lowDampFilters[idx].processLowShelfCut(s, lowShelfG, lowShelfGain);
            s = midDampFilters[idx].process(s, midA1, midA2, midA3, midK, midDepth);
            s = highDampFilters[idx].processLowpass(s, highDampG);

            // 4. Physical RT60 decay gain applied BEFORE Mineral Pigment soft-clipper (DSP_RULES.md §2)
            const double delaySeconds = juce::jmax(0.002, baseSamples / currentSampleRate);
            const double decayGain = juce::jlimit(0.0, 0.9990, std::pow(10.0, -3.0 * delaySeconds / decaySec));
            s = mineralPigmentClip(s * decayGain, clipCeiling, harmonics);

            fdnRead[idx] = s;
        }

        // 5. Orthogonal 16x16 scattering matrix: FWHT followed by strictly lossless Givens rotations
        //    (||R(theta) * H||_2 == 1.0 for ALL matrixMix in [0, 1], eliminating mid-morph energy loss)
        scatterBase = fdnRead;
        fwht16(scatterBase);

        if (matrixMix > 1e-6)
        {
            const double theta = matrixMix * (0.5 * kPi);
            const double c1 = std::cos(theta);
            const double s1 = std::sin(theta);
            for (int i = 0; i < kNumFdnLines; i += 2)
            {
                const size_t a = static_cast<size_t>(i);
                const size_t b = static_cast<size_t>(kPermIdx[a]);
                if (a != b)
                {
                    const double va = scatterBase[a];
                    const double vb = scatterBase[b];
                    scatterBase[a] = c1 * va - s1 * vb;
                    scatterBase[b] = s1 * va + c1 * vb;
                }
            }

            const double theta2 = theta * 0.73;
            const double c2 = std::cos(theta2);
            const double s2 = std::sin(theta2);
            for (int i = 0; i < 8; ++i)
            {
                const size_t a = static_cast<size_t>(i);
                const size_t b = static_cast<size_t>(i + 8);
                const double va = scatterBase[a];
                const double vb = scatterBase[b];
                scatterBase[a] = c2 * va - s2 * vb;
                scatterBase[b] = s2 * va + c2 * vb;
            }
        }

        // 6. Sum with diffused input and write back clamped (DSP_RULES.md §4)
        double lateL = 0.0;
        double lateR = 0.0;
        const double injL = diffL * kInjectNorm;
        const double injR = diffR * kInjectNorm;
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            const double inj = ((i & 1) == 0) ? (((i & 2) == 0) ? injL : -injL)
                                              : (((i & 2) == 0) ? injR : -injR);
            const double writeVal = clampState(scatterBase[idx] + inj);
            fdnLines[idx].push(writeVal);

            lateL += fdnRead[idx] * kReadoutSignL[idx];
            lateR += fdnRead[idx] * kReadoutSignR[idx];
        }
        lateL *= kReadoutNorm;
        lateR *= kReadoutNorm;

        // Publish per-channel energy periodically via relaxed atomics (never on UI thread)
        if (--meterCountdown <= 0)
        {
            meterCountdown = kMeterUpdateInterval;
            for (int i = 0; i < kNumFdnLines; ++i)
            {
                const size_t idx = static_cast<size_t>(i);
                const float prev = fdnEnergy[idx].load(std::memory_order_relaxed);
                const float next = static_cast<float>(juce::jlimit(0.0, 1.0,
                    std::max(fdnEnergyAccum[idx] * 2.4, static_cast<double>(prev) * meterDecay)));
                fdnEnergy[idx].store(next, std::memory_order_relaxed);
                fdnEnergyAccum[idx] = 0.0;
            }
        }

        // Exact-endpoint Dry/Wet output sum (no hidden limiter or master tanh!)
        const double wetL = erL + lateL;
        const double wetR = erR + lateR;

        double mixL = 0.0;
        double mixR = 0.0;
        if (wetGain <= 0.0 && dryGain >= 1.0)
        {
            mixL = dryInL;
            mixR = dryInR;
        }
        else if (dryGain <= 0.0 && wetGain >= 1.0)
        {
            mixL = wetL;
            mixR = wetR;
        }
        else
        {
            mixL = dryGain * dryInL + wetGain * wetL;
            mixR = dryGain * dryInR + wetGain * wetR;
        }

        // Final mandatory per-sample hard safety clamp at [-2.0, 2.0] (+6 dBFS) (AGENTS.md §7)
        if (isMono)
        {
            const double mono = sanitizeFinite(0.5 * (mixL + mixR), kOutputSafetyClamp);
            outL[n] = static_cast<SampleType>(mono);
        }
        else
        {
            outL[n] = static_cast<SampleType>(sanitizeFinite(mixL, kOutputSafetyClamp));
            if (outR != nullptr)
                outR[n] = static_cast<SampleType>(sanitizeFinite(mixR, kOutputSafetyClamp));
        }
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

//==============================================================================
bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

//==============================================================================
void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    xml->setAttribute("version", 1);

    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml->setAttribute(withId->paramID, static_cast<double>(withId->getValue()));
    }

    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("yoinreverb"))
        return;

    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (xmlState->hasAttribute(withId->paramID))
            {
                const double raw = sanitizeFinite(xmlState->getDoubleAttribute(withId->paramID,
                    static_cast<double>(withId->getDefaultValue())), 1.0);
                const float safeNorm = juce::jlimit(0.0f, 1.0f, static_cast<float>(raw));
                withId->setValueNotifyingHost(safeNorm);
            }
        }
    }
    snapNextBlock.store(true, std::memory_order_relaxed);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
