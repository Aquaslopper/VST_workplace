#pragma once

// JUCE-free reverb engine for YoinReverb (architecture-layers.md layer 1:
// standard library only, templated on float/double sample type).
// Design, gain map and loop-energy argument: plugins/YoinReverb/DESIGN.md.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yoinreverb
{

inline constexpr int kNumLines = 16;
inline constexpr int kNumEarlyTapsPerChannel = 12; // 24 taps total
inline constexpr int kNumDiffuserStages = 4;
inline constexpr int kNumCards = 12;
inline constexpr double kPi = 3.14159265358979323847;
inline constexpr double kTwoPi = 2.0 * kPi;

// Mutually prime FDN lengths: prime sample counts at 44.1 kHz
// (28.5–76.9 ms). Lengths are used in physical ms at every sample rate.
inline constexpr std::array<int, kNumLines> kBaseDelaySamples44k {
    1259, 1409, 1523, 1657, 1789, 1949, 2083, 2237,
    2371, 2521, 2671, 2789, 2927, 3089, 3257, 3391
};
inline constexpr double baseDelayMs(int line) noexcept
{
    return static_cast<double>(kBaseDelaySamples44k[static_cast<size_t>(line)]) / 44.1;
}

// Early-reflection tap spacings (ms), uneven, stereo ITD offsets.
inline constexpr std::array<double, kNumEarlyTapsPerChannel> kEarlyTapsMsL {
    4.7, 6.1, 8.9, 13.7, 16.9, 20.3, 29.3, 40.9, 55.1, 72.7, 93.9, 118.7
};
inline constexpr std::array<double, kNumEarlyTapsPerChannel> kEarlyTapsMsR {
    5.3, 7.7, 10.6, 15.4, 18.8, 22.7, 31.9, 44.3, 59.3, 77.9, 100.7, 126.1
};
// Alternating-sign, decaying tap gains; sum |g| = 1.39 per channel.
inline constexpr std::array<double, kNumEarlyTapsPerChannel> kEarlyTapGains {
    0.26, -0.22, 0.19, -0.16, 0.13, -0.11, 0.09, -0.07, 0.06, -0.05, 0.04, -0.03
};

// Input diffuser spacings (ms): prime sample counts 149/223/337/499 at 44.1 kHz.
inline constexpr std::array<double, kNumDiffuserStages> kDiffuserMs {
    149.0 / 44.1, 223.0 / 44.1, 337.0 / 44.1, 499.0 / 44.1
};
inline constexpr std::array<double, kNumDiffuserStages> kDiffuserCoeff {
    0.75, 0.62, 0.50, 0.38
};

// Per-line FDN output tap variation (documented gain staging, <= 1).
inline constexpr std::array<double, kNumLines> kTankTapVar {
    1.00, 0.85, 0.92, 0.78, 0.95, 0.82, 0.88, 0.74,
    0.90, 0.80, 0.97, 0.84, 0.93, 0.79, 0.87, 0.91
};

// Asynchronous modulation rate ratios (incommensurate by design).
inline constexpr std::array<double, kNumLines> kModRatios {
    0.83, 0.97, 1.07, 1.19, 0.89, 1.13, 1.29, 0.94,
    1.03, 1.23, 0.87, 1.11, 0.99, 1.17, 0.91, 1.27
};

struct CardTopology
{
    double sizeMul = 1.0;
    double t60Mul = 1.0;
    double dampHighAdd = 0.0; // percentage points, clamped after summing
    double dampMidAdd = 0.0;
    double dampLowAdd = 0.0;
    double modMul = 1.0;
    double washAdd = 0.0;     // percentage points
    double earlyMul = 1.0;
    double edgeAdd = 0.0;     // percentage points of softness
    double harmMul = 1.0;
};

// Macro-topologies, Jan..Dec. Anchors from the design text: Jan pine is
// tight/bright with crisp early reflections, Aug pampas is a long heavily
// saturated tail, Oct maple has tight dry early reflections, Nov willow
// opens the diffusers, deepens modulation and darkens the tail.
inline constexpr std::array<CardTopology, kNumCards> kCards {{
    { 0.85, 0.85, -30.0, -10.0, -10.0, 0.7, -10.0, 1.15, -30.0, 0.80 }, // Jan Pine
    { 0.90, 0.90, -15.0,  -5.0,  -5.0, 0.8,  -5.0, 1.05, -15.0, 0.90 }, // Feb Plum
    { 1.00, 1.00,   0.0,   0.0,   0.0, 1.0,   0.0, 1.00,   0.0, 1.00 }, // Mar Cherry (neutral)
    { 1.05, 1.10,  10.0,   5.0,   0.0, 1.2,  10.0, 0.90,  15.0, 1.00 }, // Apr Wisteria
    { 0.95, 0.95, -10.0,  10.0, -10.0, 0.9,   0.0, 1.10, -10.0, 0.90 }, // May Iris
    { 1.10, 1.15,   5.0,  10.0,  10.0, 1.0,   5.0, 0.95,  10.0, 1.20 }, // Jun Peony
    { 1.00, 1.05,  15.0,  15.0,   5.0, 1.3,  15.0, 0.85,  20.0, 1.10 }, // Jul Bush Clover
    { 1.30, 1.60,  20.0,   5.0,  15.0, 1.1,  10.0, 0.80,  10.0, 1.40 }, // Aug Pampas
    { 1.15, 1.20,  10.0,  20.0,  10.0, 1.4,  20.0, 0.85,  25.0, 1.10 }, // Sep Chrysanthemum
    { 0.90, 0.90, -20.0,  -5.0,   5.0, 0.8,  -5.0, 0.70, -20.0, 1.00 }, // Oct Maple
    { 1.15, 1.25,  30.0,  10.0,  20.0, 1.8,  25.0, 0.75,  30.0, 1.10 }, // Nov Willow
    { 1.20, 1.35,  15.0,  15.0,  25.0, 1.2,  15.0, 0.90,  15.0, 1.25 }, // Dec Paulownia
}};

inline constexpr double kMaxSizeEff = 3.9; // Size 300 % x largest card sizeMul 1.30
inline constexpr double kSoftClipCeiling = 0.45;
// Per-band damping caps: a line circulates ~15-35x/sec, so per-lap
// section coefficients must stay small or the tail dies in <1 s
// regardless of Decay (measured; see DESIGN.md).
inline constexpr double kDampHighCap = 0.55;
inline constexpr double kDampMidCap = 0.30;
inline constexpr double kDampLowCap = 0.30;

struct Params
{
    double preDelayMs = 20.0;
    double earlyLevel = 0.35;
    double edge = 0.50;      // 0 = hard edge, 1 = soft
    double wash = 0.65;
    double decaySec = 1.80;  // T60 before card multiplier
    double sizePct = 100.0;
    double dampHigh = 0.35;
    double dampMid = 0.20;
    double dampLow = 0.10;
    double harmonics = 0.20;
    double modDepth = 0.18;
    double modRateHz = 0.40;
    double dry = 1.00;
    double wet = 0.70;
    int card = 0;

    Params sanitised() const noexcept
    {
        Params p = *this;
        const auto cl = [](double v, double lo, double hi) noexcept
        {
            return (v >= lo && v <= hi) ? v : (v < lo ? lo : (v > hi ? hi : lo));
        };
        p.preDelayMs = cl(p.preDelayMs, 0.0, 300.0);
        p.earlyLevel = cl(p.earlyLevel, 0.0, 1.0);
        p.edge = cl(p.edge, 0.0, 1.0);
        p.wash = cl(p.wash, 0.0, 1.0);
        p.decaySec = cl(p.decaySec, 0.20, 6.00);
        p.sizePct = cl(p.sizePct, 25.0, 300.0);
        p.dampHigh = cl(p.dampHigh, 0.0, 1.0);
        p.dampMid = cl(p.dampMid, 0.0, 1.0);
        p.dampLow = cl(p.dampLow, 0.0, 1.0);
        p.harmonics = cl(p.harmonics, 0.0, 1.0);
        p.modDepth = cl(p.modDepth, 0.0, 1.0);
        p.modRateHz = cl(p.modRateHz, 0.05, 5.00);
        p.dry = cl(p.dry, 0.0, 1.0);
        p.wet = cl(p.wet, 0.0, 1.0);
        p.card = p.card < 0 ? 0 : (p.card > kNumCards - 1 ? kNumCards - 1 : p.card);
        return p;
    }
};

// Range-check sanitisation (never isnan/isinf: unsafe under /fp:fast).
inline double saneClamp(double v, double lo, double hi) noexcept
{
    if (! (v >= -100.0 && v <= 100.0))
        return 0.0;
    return v < lo ? lo : (v > hi ? hi : v);
}

inline double onePoleCoeff(double cutoffHz, double sampleRate) noexcept
{
    const double f = std::min(std::max(cutoffHz, 0.0), sampleRate * 0.45);
    return 1.0 - std::exp(-kTwoPi * f / sampleRate);
}

// Analytic feedback gain for one line. Always in [0, 0.999]; the legal
// parameter space never exceeds ~0.9959 (see DESIGN.md).
inline double feedbackGain(double lineSeconds, double t60Seconds) noexcept
{
    if (! (t60Seconds > 0.0) || ! (lineSeconds > 0.0))
        return 0.0;
    const double g = std::exp(-3.0 * lineSeconds * std::log(10.0) / t60Seconds);
    return std::min(std::max(g, 0.0), 0.999);
}

// Walsh-Hadamard sign with per-card row/column permutations and sign
// flips. Orthonormal for every card (permutations/signs preserve it).
inline int hadamardSign(int card, int i, int j) noexcept
{
    static constexpr std::array<int, kNumCards> kRowStep { 1, 3, 5, 7, 9, 11, 13, 15, 3, 7, 11, 13 };
    static constexpr std::array<int, kNumCards> kColStep { 1, 5, 9, 13, 3, 7, 11, 15, 9, 13, 5, 7 };
    const int c = card < 0 ? 0 : (card > kNumCards - 1 ? kNumCards - 1 : card);
    const int ri = (i * kRowStep[static_cast<size_t>(c)] + c * 3) & 15;
    const int cj = (j * kColStep[static_cast<size_t>(c)] + c * 5) & 15;
    int bits = ri & cj;
    int parity = 0;
    while (bits != 0) { parity ^= (bits & 1); bits >>= 1; }
    int sign = parity != 0 ? -1 : 1;
    if (((i * 3 + c * 7) % 5) == 0)
        sign = -sign;
    if (((j * 5 + c * 11) % 7) == 0)
        sign = -sign;
    return sign;
}

// Analytic magnitude of the 3-band damping cascade at freqHz.
// Slider inputs are raw 0..1 amounts (the 0.85 cap is applied here,
// exactly as in the time-domain code path).
inline double dampingMagnitude(double freqHz, double sampleRate,
                               double high, double mid, double low) noexcept
{
    const auto lp = [sampleRate, freqHz](double cutoff) noexcept
    {
        const double a = onePoleCoeff(cutoff, sampleRate);
        const double w = kTwoPi * freqHz / sampleRate;
        const double re = 1.0 - (1.0 - a) * std::cos(w);
        const double im = (1.0 - a) * std::sin(w);
        const double den = re * re + im * im;
        return std::array<double, 2> { a * re / den, -a * im / den }; // {Re, Im} of LP
    };
    const auto mul = [](const std::array<double, 2>& x, const std::array<double, 2>& y) noexcept
    {
        return std::array<double, 2> { x[0] * y[0] - x[1] * y[1], x[0] * y[1] + x[1] * y[0] };
    };
    const auto mag = [](const std::array<double, 2>& x) noexcept
    {
        return std::sqrt(x[0] * x[0] + x[1] * x[1]);
    };
    const std::array<double, 2> one { 1.0, 0.0 };
    const double h = kDampHighCap * std::min(std::max(high, 0.0), 1.0);
    const double m = kDampMidCap * std::min(std::max(mid, 0.0), 1.0);
    const double l = kDampLowCap * std::min(std::max(low, 0.0), 1.0);
    const auto lp250 = lp(250.0);
    const auto lp4k = lp(4000.0);
    const std::array<double, 2> lowSec { one[0] - l * lp250[0], one[1] - l * lp250[1] };
    const std::array<double, 2> band { lp4k[0] - lp250[0], lp4k[1] - lp250[1] };
    const std::array<double, 2> midSec { one[0] - m * band[0], one[1] - m * band[1] };
    const std::array<double, 2> highSec { (1.0 - h) + h * lp4k[0], h * lp4k[1] };
    return mag(mul(mul(lowSec, midSec), highSec));
}

inline bool isPrimeDelay(int n) noexcept
{
    if (n < 2)
        return false;
    for (int d = 2; d * d <= n; ++d)
        if (n % d == 0)
            return false;
    return true;
}

template <typename SampleType>
class YoinEngine
{
public:
    YoinEngine() { snapParams(Params {}.sanitised()); }

    void prepare(double sampleRate)
    {
        sampleRate_ = (sampleRate >= 8000.0 && sampleRate <= 384000.0) ? sampleRate : 44100.0;
        smoothCoef_ = 1.0 - std::exp(-1.0 / (0.025 * sampleRate_));
        for (auto* s : { &smoothPreDelay_, &smoothEarly_, &smoothEdge_, &smoothWash_,
                         &smoothDecay_, &smoothSize_, &smoothDampHigh_, &smoothDampMid_,
                         &smoothDampLow_, &smoothHarmonics_, &smoothModDepth_,
                         &smoothModRate_, &smoothDry_, &smoothWet_ })
            s->coef = smoothCoef_;
        morphCoef_ = 1.0 - std::exp(-1.0 / ((0.8 / 3.0) * sampleRate_)); // ~95 % settled in 0.8 s
        glideCoef_ = 1.0 - std::exp(-kTwoPi * 20.0 / sampleRate_);       // 20 Hz, DSP_RULES §5
        dcCoef_ = std::exp(-kTwoPi * 15.0 / sampleRate_);                // 15 Hz DC blocker
        lp250Coef_ = onePoleCoeff(250.0, sampleRate_);
        lp4kCoef_ = onePoleCoeff(4000.0, sampleRate_);
        tapLpCoef_ = onePoleCoeff(3500.0, sampleRate_);

        const auto cap = [this](double ms) noexcept
        {
            return static_cast<int>(std::ceil(ms * 0.001 * sampleRate_)) + 16;
        };
        preDelayRing_.prepare(cap(300.0));
        preDelayRingR_.prepare(cap(300.0));
        const double erMaxMs = kEarlyTapsMsR.back() * (0.7 + 0.3 * kMaxSizeEff);
        for (auto& ring : earlyRings_)
            ring.prepare(cap(erMaxMs + 1.0));
        const double diffMaxMs = kDiffuserMs.back() * (0.6 + 0.4 * kMaxSizeEff);
        for (auto& stage : diffuserRings_)
            for (auto& ring : stage)
                ring.prepare(cap(diffMaxMs + 1.0));
        for (int i = 0; i < kNumLines; ++i)
            tankRings_[static_cast<size_t>(i)].prepare(
                cap(baseDelayMs(i) * kMaxSizeEff + 1.0));

        reset();
    }

    void reset()
    {
        preDelayRing_.reset();
        preDelayRingR_.reset();
        for (auto& ring : earlyRings_)
            ring.reset();
        for (auto& stage : diffuserRings_)
            for (auto& ring : stage)
                ring.reset();
        for (auto& ring : tankRings_)
            ring.reset();
        dcXPrev_.fill(0.0);
        dcYPrev_.fill(0.0);
        lpLow_.fill(0.0);
        lpMid250_.fill(0.0);
        lpMid4k_.fill(0.0);
        lpHigh_.fill(0.0);
        for (auto& s : earlyLp_)
            s.fill(0.0);
        for (int i = 0; i < kNumLines; ++i)
            modPhase_[static_cast<size_t>(i)] = static_cast<double>(i) * 2.399963229728653; // golden-angle spread
        snapParams(target_);
    }

    void setParams(const Params& p) { target_ = p.sanitised(); }

    void snapParams(const Params& p)
    {
        target_ = p.sanitised();
        smoothPreDelay_.snap(target_.preDelayMs);
        smoothEarly_.snap(target_.earlyLevel);
        smoothEdge_.snap(target_.edge);
        smoothWash_.snap(target_.wash);
        smoothDecay_.snap(target_.decaySec);
        smoothSize_.snap(target_.sizePct);
        smoothDampHigh_.snap(target_.dampHigh);
        smoothDampMid_.snap(target_.dampMid);
        smoothDampLow_.snap(target_.dampLow);
        smoothHarmonics_.snap(target_.harmonics);
        smoothModDepth_.snap(target_.modDepth);
        smoothModRate_.snap(target_.modRateHz);
        smoothDry_.snap(target_.dry);
        smoothWet_.snap(target_.wet);
        const CardTopology& c = kCards[static_cast<size_t>(target_.card)];
        morphSize_ = c.sizeMul;
        morphT60_ = c.t60Mul;
        morphDampHigh_ = c.dampHighAdd;
        morphDampMid_ = c.dampMidAdd;
        morphDampLow_ = c.dampLowAdd;
        morphMod_ = c.modMul;
        morphWash_ = c.washAdd;
        morphEarly_ = c.earlyMul;
        morphEdge_ = c.edgeAdd;
        morphHarmonics_ = c.harmMul;
        const double sizeEff = std::min(std::max(target_.sizePct * 0.01 * morphSize_, 0.05), 4.0);
        preDelayState_ = target_.preDelayMs * 0.001 * sampleRate_;
        tankScaleState_ = sizeEff;
        diffuserScaleState_ = 0.6 + 0.4 * sizeEff;
        erScaleState_ = 0.7 + 0.3 * sizeEff;
        for (int i = 0; i < kNumLines; ++i)
            lineDelayState_[static_cast<size_t>(i)] = baseDelayMs(i) * 0.001 * sampleRate_ * sizeEff;
    }

    const Params& targetParams() const noexcept { return target_; }
    double sampleRate() const noexcept { return sampleRate_; }

    void processBlock(const SampleType* inL, const SampleType* inR,
                      SampleType* outL, SampleType* outR, int numSamples) noexcept
    {
        for (int n = 0; n < numSamples; ++n)
        {
            double oL = 0.0;
            double oR = 0.0;
            processSample(static_cast<double>(inL[n]), static_cast<double>(inR[n]), oL, oR);
            outL[n] = static_cast<SampleType>(oL);
            outR[n] = static_cast<SampleType>(oR);
        }
    }

private:
    struct Ring
    {
        std::vector<SampleType> buf;
        int writePos = 0;

        void prepare(int capacity) noexcept
        {
            buf.assign(static_cast<size_t>(std::max(capacity, 32)), SampleType(0));
            writePos = 0;
        }
        void reset() noexcept
        {
            std::fill(buf.begin(), buf.end(), SampleType(0));
            writePos = 0;
        }
        void push(double v) noexcept
        {
            buf[static_cast<size_t>(writePos)] = static_cast<SampleType>(v);
            if (++writePos >= static_cast<int>(buf.size()))
                writePos = 0;
        }
        // Cubic (Lagrange) fractional read, clamped to the neighbour
        // range so interpolation can never boost (DSP_RULES §5).
        double read(double delaySamples) const noexcept
        {
            const int capN = static_cast<int>(buf.size());
            const double d = std::min(std::max(delaySamples, 2.0), static_cast<double>(capN - 5));
            const double newest = writePos == 0 ? static_cast<double>(capN - 1)
                                                : static_cast<double>(writePos - 1);
            double pos = newest - d;
            pos = std::fmod(pos, static_cast<double>(capN));
            if (pos < 0.0)
                pos += static_cast<double>(capN);
            const int i0 = static_cast<int>(std::floor(pos));
            const double f = pos - static_cast<double>(i0);
            const auto at = [this, capN](int idx) noexcept
            {
                int m = idx % capN;
                if (m < 0)
                    m += capN;
                return static_cast<double>(buf[static_cast<size_t>(m)]);
            };
            const double y0 = at(i0 - 1);
            const double y1 = at(i0);
            const double y2 = at(i0 + 1);
            const double y3 = at(i0 + 2);
            const double w0 = -(f * (f - 1.0) * (f - 2.0)) / 6.0;
            const double w1 = ((f + 1.0) * (f - 1.0) * (f - 2.0)) / 2.0;
            const double w2 = -((f + 1.0) * f * (f - 2.0)) / 2.0;
            const double w3 = ((f + 1.0) * f * (f - 1.0)) / 6.0;
            double v = w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3;
            const double lo = std::min(std::min(y0, y1), std::min(y2, y3));
            const double hi = std::max(std::max(y0, y1), std::max(y2, y3));
            v = std::min(std::max(v, lo), hi);
            return (v >= -100.0 && v <= 100.0) ? v : 0.0;
        }
    };

    struct Smoother
    {
        double cur = 0.0;
        double target = 0.0;
        double coef = 0.1;
        void snap(double v) noexcept { cur = target = v; }
        double next() noexcept
        {
            cur += coef * (target - cur);
            return cur;
        }
    };

    static double clamp01(double v) noexcept
    {
        return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
    }
    // Mandatory final guard (AGENTS.md §7): hard-clamp every finite
    // magnitude to [-2, 2]; NaN (all comparisons false) degrades to 0.
    static double finalClamp(double v) noexcept
    {
        if (v > 2.0)
            return 2.0;
        if (v < -2.0)
            return -2.0;
        if (v >= -2.0 && v <= 2.0)
            return v;
        return 0.0; // NaN only: Inf compares > 2 / < -2 above
    }
    static double softClip(double v) noexcept
    {
        const double s = saneClamp(v, -100.0, 100.0);
        return kSoftClipCeiling * std::tanh(s / kSoftClipCeiling);
    }
    double lpUpdate(double& state, double x, double coef) noexcept
    {
        state += coef * (x - state);
        state = saneClamp(state, -100.0, 100.0);
        return state;
    }

    void syncTargets() noexcept
    {
        smoothPreDelay_.target = target_.preDelayMs;
        smoothEarly_.target = target_.earlyLevel;
        smoothEdge_.target = target_.edge;
        smoothWash_.target = target_.wash;
        smoothDecay_.target = target_.decaySec;
        smoothSize_.target = target_.sizePct;
        smoothDampHigh_.target = target_.dampHigh;
        smoothDampMid_.target = target_.dampMid;
        smoothDampLow_.target = target_.dampLow;
        smoothHarmonics_.target = target_.harmonics;
        smoothModDepth_.target = target_.modDepth;
        smoothModRate_.target = target_.modRateHz;
        smoothDry_.target = target_.dry;
        smoothWet_.target = target_.wet;
    }

    void processSample(double inRawL, double inRawR, double& outL, double& outR) noexcept
    {
        syncTargets();
        const double preMs = smoothPreDelay_.next();
        const double earlyLv = smoothEarly_.next();
        const double edge0 = smoothEdge_.next();
        const double wash0 = smoothWash_.next();
        const double decaySec = smoothDecay_.next();
        const double sizePct = smoothSize_.next();
        const double dampH0 = smoothDampHigh_.next();
        const double dampM0 = smoothDampMid_.next();
        const double dampL0 = smoothDampLow_.next();
        const double harm0 = smoothHarmonics_.next();
        const double modDepth0 = smoothModDepth_.next();
        const double modRate = smoothModRate_.next();
        const double dryGain = smoothDry_.next();
        const double wetGain = smoothWet_.next();

        const CardTopology& cardT = kCards[static_cast<size_t>(target_.card)];
        const auto morph = [this](double& state, double targetV) noexcept
        {
            state += morphCoef_ * (targetV - state);
            return state;
        };
        morph(morphSize_, cardT.sizeMul);
        morph(morphT60_, cardT.t60Mul);
        morph(morphDampHigh_, cardT.dampHighAdd);
        morph(morphDampMid_, cardT.dampMidAdd);
        morph(morphDampLow_, cardT.dampLowAdd);
        morph(morphMod_, cardT.modMul);
        morph(morphWash_, cardT.washAdd);
        morph(morphEarly_, cardT.earlyMul);
        morph(morphEdge_, cardT.edgeAdd);
        morph(morphHarmonics_, cardT.harmMul);

        const double sizeEff = std::min(std::max(sizePct * 0.01 * morphSize_, 0.05), 4.0);
        const double t60Eff = std::max(decaySec * morphT60_, 0.05);
        const double washEff = clamp01(wash0 + morphWash_ * 0.01);
        const double edgeEff = clamp01(edge0 + morphEdge_ * 0.01);
        const double harmEff = clamp01(harm0 * morphHarmonics_);
        const double earlyEff = earlyLv * morphEarly_;
        const double modDepthEff = clamp01(modDepth0 * morphMod_);
        const double cH = kDampHighCap * clamp01(dampH0 + morphDampHigh_ * 0.01);
        const double cM = kDampMidCap * clamp01(dampM0 + morphDampMid_ * 0.01);
        const double cL = kDampLowCap * clamp01(dampL0 + morphDampLow_ * 0.01);

        const auto glide = [this](double state, double targetV) noexcept
        {
            return state + glideCoef_ * (targetV - state);
        };
        preDelayState_ = glide(preDelayState_, preMs * 0.001 * sampleRate_);
        tankScaleState_ = glide(tankScaleState_, sizeEff);
        diffuserScaleState_ = glide(diffuserScaleState_, 0.6 + 0.4 * sizeEff);
        erScaleState_ = glide(erScaleState_, 0.7 + 0.3 * sizeEff);

        const double inL = saneClamp(inRawL, -100.0, 100.0);
        const double inR = saneClamp(inRawR, -100.0, 100.0);

        // Pre-delay (wet path only).
        preDelayRing_.push(inL);
        preDelayRingR_.push(inR);
        const double pdL = preDelayRing_.read(preDelayState_);
        const double pdR = preDelayRingR_.read(preDelayState_);

        // Early reflections (24 taps total).
        earlyRings_[0].push(pdL);
        earlyRings_[1].push(pdR);
        double erL = 0.0;
        double erR = 0.0;
        const double shadow = edgeEff * 0.85;
        for (int t = 0; t < kNumEarlyTapsPerChannel; ++t)
        {
            const double gTap = kEarlyTapGains[static_cast<size_t>(t)];
            const double vL = earlyRings_[0].read(kEarlyTapsMsL[static_cast<size_t>(t)] * 0.001 * sampleRate_ * erScaleState_);
            const double vR = earlyRings_[1].read(kEarlyTapsMsR[static_cast<size_t>(t)] * 0.001 * sampleRate_ * erScaleState_);
            const double sL = lpUpdate(earlyLp_[0][static_cast<size_t>(t)], vL, tapLpCoef_);
            const double sR = lpUpdate(earlyLp_[1][static_cast<size_t>(t)], vR, tapLpCoef_);
            erL += gTap * ((1.0 - shadow) * vL + shadow * sL);
            erR += gTap * ((1.0 - shadow) * vR + shadow * sR);
        }
        erL *= earlyEff;
        erR *= earlyEff;

        // Input diffusers (states run even when bypass-blended out).
        double diffL = pdL;
        double diffR = pdR;
        for (int s = 0; s < kNumDiffuserStages; ++s)
        {
            const double g = kDiffuserCoeff[static_cast<size_t>(s)] * washEff * 0.85;
            const double lenL = kDiffuserMs[static_cast<size_t>(s)] * 0.001 * sampleRate_ * diffuserScaleState_;
            const double dL = diffuserRings_[static_cast<size_t>(s)][0].read(lenL);
            const double vL = saneClamp(diffL - g * dL, -100.0, 100.0);
            diffuserRings_[static_cast<size_t>(s)][0].push(vL);
            diffL = saneClamp(dL + g * vL, -100.0, 100.0);
            const double dR = diffuserRings_[static_cast<size_t>(s)][1].read(lenL);
            const double vR = saneClamp(diffR - g * dR, -100.0, 100.0);
            diffuserRings_[static_cast<size_t>(s)][1].push(vR);
            diffR = saneClamp(dR + g * vR, -100.0, 100.0);
        }
        const double washBlend = std::min(washEff / 0.05, 1.0); // exact bypass at Wash 0 %
        const double tankInL = (1.0 - washBlend) * pdL + washBlend * diffL;
        const double tankInR = (1.0 - washBlend) * pdR + washBlend * diffR;

        // FDN lines.
        std::array<double, kNumLines> damped {};
        std::array<double, kNumLines> feedbackVec {};
        const double modMaxSamples = 0.0015 * sampleRate_;
        const int card = target_.card;
        for (int i = 0; i < kNumLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            lineDelayState_[idx] = glide(lineDelayState_[idx],
                                          baseDelayMs(i) * 0.001 * sampleRate_ * tankScaleState_);
            double modOffset = 0.0;
            if (modDepthEff > 0.0)
            {
                modPhase_[idx] += kTwoPi * modRate * kModRatios[idx] / sampleRate_;
                if (modPhase_[idx] >= kTwoPi)
                    modPhase_[idx] -= kTwoPi;
                modOffset = modDepthEff * modMaxSamples * std::sin(modPhase_[idx]);
                const double capOff = 0.30 * lineDelayState_[idx];
                modOffset = std::min(std::max(modOffset, -capOff), capOff);
            }
            const double delayed = tankRings_[idx].read(lineDelayState_[idx] + modOffset);

            // DC blocker (in-loop, 15 Hz).
            const double dc = saneClamp(delayed - dcXPrev_[idx] + dcCoef_ * dcYPrev_[idx], -2.0, 2.0);
            dcXPrev_[idx] = delayed;
            dcYPrev_[idx] = dc;

            // 3-band damping: Low, then Mid, then High sections.
            double y = dc;
            y = y - cL * lpUpdate(lpLow_[idx], y, lp250Coef_);
            const double band = lpUpdate(lpMid4k_[idx], y, lp4kCoef_)
                              - lpUpdate(lpMid250_[idx], y, lp250Coef_);
            y = y - cM * band;
            y = (1.0 - cH) * y + cH * lpUpdate(lpHigh_[idx], y, lp4kCoef_);
            y = saneClamp(y, -2.0, 2.0);
            damped[idx] = y;

            const double g = feedbackGain(lineDelayState_[idx] / sampleRate_, t60Eff);
            const double prod = y * g;
            const double mineral = (1.0 - harmEff) * softClip(prod)
                                 + harmEff * softClip(3.5 * prod) / 3.5;
            feedbackVec[idx] = saneClamp(mineral, -2.0, 2.0);
        }

        double tankL = 0.0;
        double tankR = 0.0;
        for (int i = 0; i < kNumLines; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            double fed = 0.0;
            for (int j = 0; j < kNumLines; ++j)
                fed += static_cast<double>(hadamardSign(card, i, j)) * feedbackVec[static_cast<size_t>(j)];
            fed *= 0.25;
            const double inj = 0.25 * (static_cast<double>(hadamardSign(card, 0, i)) * tankInL
                                      + static_cast<double>(hadamardSign(card, 1, i)) * tankInR);
            tankRings_[idx].push(saneClamp(fed + inj, -2.0, 2.0));
            const double tap = kTankTapVar[idx];
            tankL += static_cast<double>(hadamardSign(card, 0, i)) * tap * damped[idx];
            tankR += static_cast<double>(hadamardSign(card, 1, i)) * tap * damped[idx];
        }
        tankL *= 0.25; // Walsh output taps (norm-preserving, no trim)
        tankR *= 0.25;

        const double wetL = saneClamp(erL + tankL, -100.0, 100.0);
        const double wetR = saneClamp(erR + tankR, -100.0, 100.0);
        outL = finalClamp(dryGain * inL + wetGain * wetL);
        outR = finalClamp(dryGain * inR + wetGain * wetR);
    }

    double sampleRate_ = 44100.0;
    Params target_ {};

    Smoother smoothPreDelay_, smoothEarly_, smoothEdge_, smoothWash_, smoothDecay_,
             smoothSize_, smoothDampHigh_, smoothDampMid_, smoothDampLow_,
             smoothHarmonics_, smoothModDepth_, smoothModRate_, smoothDry_, smoothWet_;

    double morphSize_ = 1.0, morphT60_ = 1.0, morphDampHigh_ = 0.0, morphDampMid_ = 0.0,
           morphDampLow_ = 0.0, morphMod_ = 1.0, morphWash_ = 0.0, morphEarly_ = 1.0,
           morphEdge_ = 0.0, morphHarmonics_ = 1.0;

    double smoothCoef_ = 0.1, morphCoef_ = 0.01, glideCoef_ = 0.01;
    double dcCoef_ = 0.99, lp250Coef_ = 0.03, lp4kCoef_ = 0.4, tapLpCoef_ = 0.4;

    double preDelayState_ = 0.0, tankScaleState_ = 1.0, diffuserScaleState_ = 1.0, erScaleState_ = 1.0;
    std::array<double, kNumLines> lineDelayState_ {};
    std::array<double, kNumLines> modPhase_ {};
    std::array<double, kNumLines> dcXPrev_ {}, dcYPrev_ {};
    std::array<double, kNumLines> lpLow_ {}, lpMid250_ {}, lpMid4k_ {}, lpHigh_ {};
    std::array<std::array<double, kNumEarlyTapsPerChannel>, 2> earlyLp_ {};

    Ring preDelayRing_;
    Ring preDelayRingR_;
    std::array<Ring, 2> earlyRings_;
    std::array<std::array<Ring, 2>, kNumDiffuserStages> diffuserRings_;
    std::array<Ring, kNumLines> tankRings_;
};

} // namespace yoinreverb
