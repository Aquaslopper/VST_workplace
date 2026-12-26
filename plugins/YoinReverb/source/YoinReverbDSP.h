#pragma once

// YoinReverb DSP core. Pure C++20, no JUCE dependency (headless tests compile
// this header on its own). See ../DESIGN.md for the safety case, the gain
// map and the parameter record; constants here are the single source of
// truth for DSP values and the processor reads its defaults from Params.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace yoin
{

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;

// ---- Tunable design constants (all reasoned in DESIGN.md) -------------------
inline constexpr double kDcBlockHz = 15.0;          // DSP_RULES S3: 10-20 Hz
inline constexpr double kSafetyKnee = 0.35;         // feedback-product clip: linear below
inline constexpr double kSafetyCeiling = 0.5;       // ...and bounded by 0.5 above
inline constexpr double kDiffuserGain = 0.7;        // |g| < 1: magnitude-1 allpass
inline constexpr double kWetCalibration = 0.80;     // output-tap calibration, documented in gain map
inline constexpr double kFdnInjectionGain = 0.5;    // per-line input injection, documented in gain map
inline constexpr double kMaxJitterFraction = 0.08;  // of lap time, hard clamp
inline constexpr double kJitterFractionAtFullDepth = 0.03;
inline constexpr double kStateCeiling = 2.0;        // DSP_RULES S4: ceiling <= 2.0
inline constexpr double kStateRange = 100.0;        // AGENTS S7 range sanitiser

inline double clamp01(double v) noexcept { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
inline double clampRange(double v, double lo, double hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Range sanitiser (never isnan/isinf under /fp:fast): anything outside the
// finite range collapses to 0, everything else is clamped to +-2.
template <typename Sample>
Sample sanitise(Sample x) noexcept
{
    double d = static_cast<double>(x);
    if (! (d >= -kStateRange && d <= kStateRange))
        d = 0.0;
    d = clampRange(d, -kStateCeiling, kStateCeiling);
    return static_cast<Sample>(d);
}

// Mineral pigment: shifted tanh, offset removed so f(0) == 0 exactly.
// Slope is sech^2(...) <= 1 everywhere; at h == 0 the caller branches away,
// and this function is also exactly identity there for exactness tests.
inline double mineralSaturate(double p, double h) noexcept
{
    if (! (h > 0.0))
        return p;
    const double drive = 1.0 + 3.0 * h;
    const double off = 0.18 * h;
    return (std::tanh(drive * p + off) - std::tanh(off)) / drive;
}

// Safety soft-clip on the feedback product (DSP_RULES S1-S2): identity up to
// the knee, then bends towards the ceiling. Slope <= 1, |out| < ceiling.
inline double safetySoftClip(double p) noexcept
{
    const double a = std::abs(p);
    if (a <= kSafetyKnee)
        return p;
    const double span = kSafetyCeiling - kSafetyKnee;
    const double bent = kSafetyKnee + span * std::tanh((a - kSafetyKnee) / span);
    return p < 0.0 ? -bent : bent;
}

// Four-point cubic B-spline weights: all >= 0, sum to 1 (non-boosting read).
inline std::array<double, 4> bsplineWeights(double mu) noexcept
{
    const double mu2 = mu * mu;
    const double mu3 = mu2 * mu;
    const double oneMinusMu = 1.0 - mu;
    return { oneMinusMu * oneMinusMu * oneMinusMu / 6.0,
             (3.0 * mu3 - 6.0 * mu2 + 4.0) / 6.0,
             (-3.0 * mu3 + 3.0 * mu2 + 3.0 * mu + 1.0) / 6.0,
             mu3 / 6.0 };
}

inline int hadamardSign(int i, int j) noexcept
{
    return (std::popcount(static_cast<unsigned>(i & j)) & 1) != 0 ? -1 : 1;
}

// ---- Twelve Cards topology table (DESIGN.md S5) ----------------------------
struct CardTopology
{
    double sizeScale;
    double decayScale;
    double dampHighOff;
    double dampMidOff;
    double dampLowOff;
    double modScale;
    double washScale;
    double erBrightOff;
    double erScale;
    double satScale;
};

inline constexpr std::array<CardTopology, 12> kCards {{
    { 0.75, 0.70, -0.35, -0.10, -0.10, 0.40, 0.60, +0.40, 1.00, 0.50 }, // Jan Matsu
    { 0.85, 0.85, -0.20, -0.05, -0.05, 0.60, 0.80, +0.25, 0.95, 0.70 }, // Feb Ume
    { 0.95, 1.00, -0.05,  0.00,  0.00, 0.80, 0.90, +0.10, 0.95, 0.80 }, // Mar Sakura
    { 1.05, 1.10, +0.10, +0.05,  0.00, 1.10, 1.05, -0.05, 0.90, 0.90 }, // Apr Fuji
    { 1.00, 1.05,  0.00, -0.05, +0.05, 1.00, 1.00, +0.05, 0.95, 0.85 }, // May Ayame
    { 1.10, 1.15, +0.05, +0.10, +0.05, 0.90, 1.00,  0.00, 0.95, 1.00 }, // Jun Botan
    { 1.05, 1.10, +0.05, +0.05, +0.10, 1.25, 1.10, -0.10, 0.90, 0.95 }, // Jul Hagi
    { 1.35, 1.50, +0.15, +0.10, +0.05, 1.30, 1.20, -0.15, 0.85, 1.40 }, // Aug Susuki
    { 1.15, 1.20, +0.10, +0.15,  0.00, 1.00, 1.10, -0.05, 0.90, 1.10 }, // Sep Kiku
    { 0.85, 0.85, -0.10, -0.15, -0.05, 0.70, 0.85, +0.20, 0.80, 0.75 }, // Oct Momiji
    { 1.15, 1.25, +0.35, +0.20, +0.10, 1.80, 1.30, -0.30, 0.85, 1.10 }, // Nov Yanagi
    { 1.25, 1.30, +0.20, +0.10, +0.15, 1.10, 1.15, -0.10, 0.90, 1.20 }, // Dec Kiri
}};

// Convex blend of neighbouring card rows; exact row at integer positions.
inline CardTopology cardTopologyAt(double position) noexcept
{
    const double p = clampRange(position, 0.0, 11.0);
    const int lo = p >= 11.0 ? 11 : static_cast<int>(std::floor(p));
    const int hi = lo >= 11 ? 11 : lo + 1;
    const double f = lo >= 11 ? 0.0 : p - static_cast<double>(lo);
    const CardTopology& a = kCards[static_cast<size_t>(lo)];
    const CardTopology& b = kCards[static_cast<size_t>(hi)];
    const auto blend = [f](double x, double y) noexcept { return x + (y - x) * f; };
    return { blend(a.sizeScale, b.sizeScale),       blend(a.decayScale, b.decayScale),
             blend(a.dampHighOff, b.dampHighOff),   blend(a.dampMidOff, b.dampMidOff),
             blend(a.dampLowOff, b.dampLowOff),     blend(a.modScale, b.modScale),
             blend(a.washScale, b.washScale),       blend(a.erBrightOff, b.erBrightOff),
             blend(a.erScale, b.erScale),           blend(a.satScale, b.satScale) };
}

// ---- Fixed tables ----------------------------------------------------------
// Sixteen mutually prime FDN lengths: samples at 44.1 kHz (DESIGN.md S2).
inline constexpr std::array<int, 16> kFdnLengthSamples {
    1249, 1327, 1439, 1543, 1657, 1777, 1901, 2039,
    2179, 2339, 2503, 2687, 2879, 3089, 3313, 3547
};

inline constexpr std::array<std::array<int, 4>, 2> kDiffuserLengthSamples {{
    { 157, 277, 397, 557 },
    { 173, 307, 409, 587 },
}};

// Early-reflection tap times (seconds, left) and signed gains (sum |g| = 0.85).
inline constexpr std::array<double, 12> kErTapTimesSec {
    0.0047, 0.0093, 0.0141, 0.0198, 0.0263, 0.0336,
    0.0419, 0.0512, 0.0617, 0.0731, 0.0854, 0.0986
};
inline constexpr std::array<double, 12> kErTapGainsL {
    0.2118, -0.1733, 0.1348, -0.1059, 0.0770, -0.0481,
    0.0337, -0.0241, 0.0173, -0.0116, 0.0077, -0.0048
};
inline constexpr std::array<double, 12> kErTapGainsR {
    -0.2118, 0.1733, -0.1348, 0.1059, -0.0770, 0.0481,
    -0.0337, 0.0241, -0.0173, 0.0116, -0.0077, 0.0048
};
// Interaural offsets added to the right taps (seconds).
inline constexpr std::array<double, 12> kErTapItdSec {
    0.0003, -0.0004, 0.0005, -0.0002, 0.0006, -0.0003,
    0.0004, -0.0005, 0.0002, -0.0006, 0.0003, -0.0004
};

// FDN output tap coefficients (DESIGN.md S2). Sign patterns are balanced and
// decorrelated from every Hadamard row (max row correlation 0.35, unit
// tested) so the tap sum does not collapse onto a single modal component.
inline constexpr std::array<double, 16> kWetTapsL {
    0.30, -0.30, -0.30, 0.30, 0.30, 0.30, -0.30, -0.30,
    -0.17, -0.17, -0.17, -0.17, 0.17, 0.17, 0.17, 0.17
};
inline constexpr std::array<double, 16> kWetTapsR {
    -0.17, -0.17, 0.17, 0.17, 0.17, 0.17, -0.17, -0.17,
    0.30, 0.30, -0.30, 0.30, -0.30, 0.30, -0.30, -0.30
};

// Per-line LFO ratios from the golden-ratio sequence (DESIGN.md S4).
inline double lfoRatio1(int i) noexcept
{
    const double seq = static_cast<double>(i) * 0.6180339887498949;
    return 0.91 + 0.37 * (seq - std::floor(seq));
}
inline double lfoRatio2(int i) noexcept { return 0.37 * lfoRatio1(i) + 0.11; }

// Display names in strip order (shared by processor text function and editor).
inline constexpr std::array<const char*, 12> kCardDisplayNames {
    "January - Matsu",     "February - Ume",      "March - Sakura",
    "April - Fuji",        "May - Ayame",         "June - Botan",
    "July - Hagi",         "August - Susuki",     "September - Kiku",
    "October - Momiji",    "November - Yanagi",   "December - Kiri",
};

// ---- Per-sample parameter snapshot (already smoothed by the processor) -----
struct Params
{
    double predelaySec = 0.020;
    double earlyLevel = 0.35;   // fraction
    double edgeSoft = 0.0;      // -1 (edge) .. +1 (soft)
    double wash = 0.60;         // fraction
    double decaySec = 2.8;
    double sizeFactor = 1.0;    // Size % / 100
    double dampHigh = 0.45;     // fractions
    double dampMid = 0.25;
    double dampLow = 0.20;
    double harmonics = 0.15;    // fraction
    double modDepth = 0.30;     // fraction
    double modRateHz = 0.18;
    double dryLevel = 1.0;      // fraction
    double wetLevel = 0.70;     // fraction
    double cardPos = 0.0;       // 0..11 morph position
};

// ---- Engine ------------------------------------------------------------------
template <typename Sample>
class YoinEngine
{
public:
    YoinEngine() { reset(); }

    void prepare(double sampleRate)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;

        prepareRing(predelayL_, secondsToSamples(0.25) + 4);
        prepareRing(predelayR_, secondsToSamples(0.25) + 4);
        prepareRing(erL_, secondsToSamples(0.20) + 8);
        prepareRing(erR_, secondsToSamples(0.20) + 8);

        for (int ch = 0; ch < 2; ++ch)
            for (int s = 0; s < 4; ++s)
            {
                const int d = samplesAt44100(kDiffuserLengthSamples[static_cast<size_t>(ch)][static_cast<size_t>(s)]);
                prepareRing(diffusers_[static_cast<size_t>(ch)][static_cast<size_t>(s)].xRing, static_cast<size_t>(d) + 2);
                prepareRing(diffusers_[static_cast<size_t>(ch)][static_cast<size_t>(s)].yRing, static_cast<size_t>(d) + 2);
                diffusers_[static_cast<size_t>(ch)][static_cast<size_t>(s)].delaySamples = d;
            }

        for (int i = 0; i < 16; ++i)
        {
            const double baseSec = static_cast<double>(kFdnLengthSamples[static_cast<size_t>(i)]) / 44100.0;
            prepareRing(lines_[static_cast<size_t>(i)].ring, static_cast<size_t>(std::ceil(baseSec * sampleRate_ * 2.8)) + 8);
        }

        dcR_ = std::exp(-kTwoPi * kDcBlockHz / sampleRate_);
        reset();
    }

    void reset()
    {
        zeroRing(predelayL_);
        zeroRing(predelayR_);
        zeroRing(erL_);
        zeroRing(erR_);
        for (auto& stagePair : diffusers_)
            for (auto& stage : stagePair)
            {
                zeroRing(stage.xRing);
                zeroRing(stage.yRing);
            }
        for (auto& line : lines_)
        {
            zeroRing(line.ring);
            line.dcPrevIn = 0;
            line.dcPrevOut = 0;
            line.lowPrevIn = 0;
            line.lowPrevOut = 0;
            line.midState = 0;
            line.highState = 0;
            line.lfoPhase1 = 0.0;
            line.lfoPhase2 = 0.0;
        }
        erStates_.fill(0);
    }

    void processSample(double inL, double inR, const Params& p, double& outL, double& outR)
    {
        const Sample inLS = sanitise(static_cast<Sample>(inL));
        const Sample inRS = sanitise(static_cast<Sample>(inR));

        const CardTopology topo = cardTopologyAt(p.cardPos);
        const double washEff = clamp01(p.wash * topo.washScale);
        const double harmonicsEff = clamp01(p.harmonics * topo.satScale);
        const double earlyEff = clampRange(p.earlyLevel * topo.erScale, 0.0, 1.15);
        const double edgeEff = clampRange(p.edgeSoft + topo.erBrightOff, -1.0, 1.0);
        const double amtHigh = clamp01(p.dampHigh + topo.dampHighOff);
        const double amtMid = clamp01(p.dampMid + topo.dampMidOff);
        const double amtLow = clamp01(p.dampLow + topo.dampLowOff);
        const double rt60Eff = std::max(0.01, std::min(18.0, p.decaySec * topo.decayScale));
        const double sizeProd = clampRange(p.sizeFactor * topo.sizeScale, 0.4, 2.8);
        const double sizeEr = clampRange(p.sizeFactor, 0.5, 2.0);
        const double jitterFrac = std::min(kMaxJitterFraction,
                                           std::max(0.0, p.modDepth) * topo.modScale * kJitterFractionAtFullDepth);

        // Per-sample coefficients (functions of the per-sample smoothed
        // parameters only, so the render is block-partition invariant).
        const double sr = sampleRate_;
        const double nyquistCap = 0.45 * sr;
        const double erFc = std::min(nyquistCap, std::exp(lerpLog(14000.0, 1200.0, (edgeEff + 1.0) * 0.5)));
        const double erAlpha = 1.0 - std::exp(-kTwoPi * erFc / sr);
        const double lowFc = 20.0 * std::pow(9.0, amtLow);
        const double lowR = std::exp(-kTwoPi * lowFc / sr);
        const double midFc = 12000.0 * std::pow(800.0 / 12000.0, amtMid);
        const double midAlpha = 1.0 - std::exp(-kTwoPi * std::min(nyquistCap, midFc) / sr);
        const double highFc = std::min(nyquistCap, 16000.0 * std::pow(0.1, amtHigh));
        const double highAlpha = 1.0 - std::exp(-kTwoPi * highFc / sr);
        const double rateHz = std::max(0.0, p.modRateHz);

        // Pre-delay (wet entrance only; dry below stays immediate).
        predelayL_.write(inLS);
        predelayR_.write(inRS);
        const double preDelaySamples = clampRange(p.predelaySec * sr, 0.0,
                                                  static_cast<double>(predelayL_.capacity() - 4));
        const Sample preL = predelayL_.readCubic(preDelaySamples);
        const Sample preR = predelayR_.readCubic(preDelaySamples);

        // Early reflections: 12 taps per channel through per-tap one-poles.
        erL_.write(preL);
        erR_.write(preR);
        Sample erOutL = 0;
        Sample erOutR = 0;
        for (int t = 0; t < 12; ++t)
        {
            const double delayL = clampRange(kErTapTimesSec[static_cast<size_t>(t)] * sizeEr * sr, 0.0,
                                             static_cast<double>(erL_.capacity() - 4));
            const double timeR = std::max(0.0005, kErTapTimesSec[static_cast<size_t>(t)] + kErTapItdSec[static_cast<size_t>(t)]);
            const double delayR = clampRange(timeR * sizeEr * sr, 0.0,
                                             static_cast<double>(erR_.capacity() - 4));
            const Sample tapL = sanitise(erL_.readCubic(delayL));
            const Sample tapR = sanitise(erR_.readCubic(delayR));

            Sample& stateL = erStates_[static_cast<size_t>(t)];
            Sample& stateR = erStates_[static_cast<size_t>(12 + t)];
            stateL = sanitise(static_cast<Sample>(static_cast<double>(stateL)
                                                  + erAlpha * (static_cast<double>(tapL) - static_cast<double>(stateL))));
            stateR = sanitise(static_cast<Sample>(static_cast<double>(stateR)
                                                  + erAlpha * (static_cast<double>(tapR) - static_cast<double>(stateR))));
            erOutL = static_cast<Sample>(static_cast<double>(erOutL)
                                         + earlyEff * kErTapGainsL[static_cast<size_t>(t)] * static_cast<double>(stateL));
            erOutR = static_cast<Sample>(static_cast<double>(erOutR)
                                         + earlyEff * kErTapGainsR[static_cast<size_t>(t)] * static_cast<double>(stateR));
        }

        // Input diffusers.
        const Sample diffL = processDiffusers(0, preL, washEff);
        const Sample diffR = processDiffusers(1, preR, washEff);

        // FDN: read -> DC block -> damping -> decay gain -> mineral ->
        // safety clip, then Hadamard scattering and write back.
        std::array<double, 16> soft {};
        double tapAccL = 0.0;
        double tapAccR = 0.0;

        for (int i = 0; i < 16; ++i)
        {
            FdnLine& line = lines_[static_cast<size_t>(i)];
            const double baseSec = static_cast<double>(kFdnLengthSamples[static_cast<size_t>(i)]) / 44100.0;
            const double lapSec = baseSec * sizeProd;

            line.lfoPhase1 += kTwoPi * rateHz * lfoRatio1(i) / sr;
            if (line.lfoPhase1 >= kTwoPi)
                line.lfoPhase1 -= kTwoPi;
            line.lfoPhase2 += kTwoPi * rateHz * lfoRatio2(i) / sr;
            if (line.lfoPhase2 >= kTwoPi)
                line.lfoPhase2 -= kTwoPi;
            const double lfo = 0.6 * std::sin(line.lfoPhase1) + 0.4 * std::sin(line.lfoPhase2);

            const double delaySamples = clampRange(lapSec * (1.0 + lfo * jitterFrac) * sr, 4.0,
                                                   static_cast<double>(line.ring.capacity() - 4));
            Sample v = sanitise(line.ring.readCubic(delaySamples));

            Sample dcOut = sanitise(static_cast<Sample>(static_cast<double>(v) - static_cast<double>(line.dcPrevIn)
                                                        + dcR_ * static_cast<double>(line.dcPrevOut)));
            line.dcPrevIn = v;
            line.dcPrevOut = dcOut;
            v = dcOut;

            Sample lowOut = sanitise(static_cast<Sample>(static_cast<double>(v) - static_cast<double>(line.lowPrevIn)
                                                         + lowR * static_cast<double>(line.lowPrevOut)));
            line.lowPrevIn = v;
            line.lowPrevOut = lowOut;
            v = lowOut;

            line.midState = sanitise(static_cast<Sample>(static_cast<double>(line.midState)
                                                         + midAlpha * (static_cast<double>(v) - static_cast<double>(line.midState))));
            v = line.midState;
            line.highState = sanitise(static_cast<Sample>(static_cast<double>(line.highState)
                                                          + highAlpha * (static_cast<double>(v) - static_cast<double>(line.highState))));
            v = line.highState;

            const double vd = static_cast<double>(v);
            tapAccL += kWetTapsL[static_cast<size_t>(i)] * vd;
            tapAccR += kWetTapsR[static_cast<size_t>(i)] * vd;

            const double decayGain = std::pow(10.0, -3.0 * lapSec / rt60Eff);
            const double product = vd * decayGain;
            const double mineral = harmonicsEff > 0.0 ? mineralSaturate(product, harmonicsEff) : product;
            soft[static_cast<size_t>(i)] = safetySoftClip(mineral);
        }

        for (int i = 0; i < 16; ++i)
        {
            double mixed = 0.0;
            for (int j = 0; j < 16; ++j)
                mixed += static_cast<double>(hadamardSign(i, j)) * soft[static_cast<size_t>(j)];
            mixed *= 0.25;
            const double injected = (i < 8 ? static_cast<double>(diffL) : static_cast<double>(diffR)) * kFdnInjectionGain;
            lines_[static_cast<size_t>(i)].ring.write(sanitise(static_cast<Sample>(mixed + injected)));
        }

        const double wetL = static_cast<double>(erOutL) + kWetCalibration * tapAccL;
        const double wetR = static_cast<double>(erOutR) + kWetCalibration * tapAccR;
        const double dryGain = clamp01(p.dryLevel);
        const double wetGain = clamp01(p.wetLevel);
        outL = static_cast<double>(sanitise(static_cast<Sample>(dryGain * static_cast<double>(inLS) + wetGain * wetL)));
        outR = static_cast<double>(sanitise(static_cast<Sample>(dryGain * static_cast<double>(inRS) + wetGain * wetR)));
    }

    double sampleRate() const noexcept { return sampleRate_; }

private:
    struct Ring
    {
        std::vector<Sample> data;
        size_t mask = 0;
        size_t writeIndex = 0;

        size_t capacity() const noexcept { return data.size(); }

        void write(Sample x) noexcept
        {
            if (data.empty())
                return;
            data[writeIndex] = x;
            writeIndex = (writeIndex + 1) & mask;
        }

        Sample readInt(size_t delay) const noexcept
        {
            if (data.empty())
                return 0;
            const size_t idx = (writeIndex - 1 - (delay & mask)) & mask;
            return data[idx];
        }

        // Cubic B-spline fractional read; delay in samples from the newest write.
        Sample readCubic(double delaySamples) const noexcept
        {
            if (data.empty())
                return 0;
            const double position = static_cast<double>(static_cast<int64_t>(writeIndex) - 1) - delaySamples;
            const double base = std::floor(position);
            const double mu = position - base;
            const auto w = bsplineWeights(mu);
            const int64_t i0 = static_cast<int64_t>(base);
            double sum = 0.0;
            for (int k = 0; k < 4; ++k)
            {
                const size_t idx = static_cast<size_t>(i0 - 1 + k) & mask;
                sum += w[static_cast<size_t>(k)] * static_cast<double>(data[idx]);
            }
            return static_cast<Sample>(sum);
        }
    };

    struct DiffuserStage
    {
        Ring xRing;
        Ring yRing;
        int delaySamples = 1;
    };

    struct FdnLine
    {
        Ring ring;
        Sample dcPrevIn = 0;
        Sample dcPrevOut = 0;
        Sample lowPrevIn = 0;
        Sample lowPrevOut = 0;
        Sample midState = 0;
        Sample highState = 0;
        double lfoPhase1 = 0.0;
        double lfoPhase2 = 0.0;
    };

    static size_t nextPow2(size_t needed) noexcept
    {
        size_t cap = 64;
        while (cap < needed)
            cap <<= 1;
        return cap;
    }

    static void prepareRing(Ring& ring, size_t needed)
    {
        ring.data.assign(nextPow2(needed), Sample { 0 });
        ring.mask = ring.data.size() - 1;
        ring.writeIndex = 0;
    }

    static void zeroRing(Ring& ring) noexcept
    {
        std::fill(ring.data.begin(), ring.data.end(), Sample { 0 });
        ring.writeIndex = 0;
    }

    static double lerpLog(double a, double b, double f) noexcept
    {
        return std::log(a) + (std::log(b) - std::log(a)) * f;
    }

    size_t secondsToSamples(double seconds) const noexcept
    {
        return static_cast<size_t>(std::ceil(seconds * sampleRate_));
    }

    int samplesAt44100(int samples) const noexcept
    {
        return std::max(1, static_cast<int>(std::round(static_cast<double>(samples) * sampleRate_ / 44100.0)));
    }

public:
    // Wash blend: at w == 0 this is exactly the dry sample.
    static double diffuserBlend(double dry, double wet, double w) noexcept
    {
        return (1.0 - w) * dry + w * wet;
    }

private:
    Sample processDiffusers(int channel, Sample input, double washBlend)
    {
        Sample signal = input;
        for (int s = 0; s < 4; ++s)
        {
            DiffuserStage& stage = diffusers_[static_cast<size_t>(channel)][static_cast<size_t>(s)];
            stage.xRing.write(signal);
            const Sample xDelayed = stage.xRing.readInt(static_cast<size_t>(stage.delaySamples));
            // yRing is read before the current output is written, so its
            // newest sample is y[n-1]: delay D-1 gives exactly y[n-D] and
            // keeps the stage a true magnitude-1 allpass.
            const Sample yDelayed = stage.yRing.readInt(static_cast<size_t>(stage.delaySamples - 1));
            const Sample y = sanitise(static_cast<Sample>(static_cast<double>(xDelayed)
                                                          - kDiffuserGain * static_cast<double>(signal)
                                                          + kDiffuserGain * static_cast<double>(yDelayed)));
            stage.yRing.write(y);
            signal = y;
        }
        // Single blend at the cascade output: blending dry into every stage
        // would compound the direct-path attenuation (0.4^4 at Wash 60 %).
        return sanitise(static_cast<Sample>(diffuserBlend(static_cast<double>(input),
                                                          static_cast<double>(signal), washBlend)));
    }

    double sampleRate_ = 44100.0;
    double dcR_ = 0.0;

    Ring predelayL_, predelayR_, erL_, erR_;
    std::array<std::array<DiffuserStage, 4>, 2> diffusers_ {};
    std::array<FdnLine, 16> lines_ {};
    std::array<Sample, 24> erStates_ {};
};

} // namespace yoin
