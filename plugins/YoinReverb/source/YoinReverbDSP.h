#pragma once

// JUCE-free FDN reverb engine for YoinReverb (architecture-layers: layer 1).
// Includes only the standard library so the standalone headless suite in
// tests/dsp_tests.cpp can compile it with plain g++ under ASan+UBSan.
// The processor is the only caller in the shipped plugin; parameter
// ranges/defaults live in PluginProcessor.cpp, conversions that are
// shared (dB->gain) live here exactly once.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yoin
{

inline double dbToGain(double decibels)
{
    return std::pow(10.0, decibels / 20.0);
}

// Bitwise-era state sanitiser (AGENTS §7): under /fp:fast, isnan/isinf
// cannot be trusted, so a state is kept only when the ordered comparison
// proves it finite and inside the documented bound; anything else
// (including NaN, whose comparisons are all false) becomes fallback.
inline double sanitiseState(double value, double bound, double fallback = 0.0)
{
    return (value >= -bound && value <= bound) ? value : fallback;
}

// Clamp with an explicit NaN-safe fallback (clampRange alone would
// pass NaN through, since both comparisons are false for it).
inline double clampBounded(double value, double bound)
{
    if (value >= -bound && value <= bound)
        return value;
    if (value > bound)
        return bound;
    if (value < -bound)
        return -bound;
    return 0.0;
}

inline double clampRange(double value, double lo, double hi)
{
    return value < lo ? lo : (value > hi ? hi : value);
}

// Physical-unit control snapshot for one block. Percentages arrive as
// fractions 0..1, levels as linear gains, times in ms/Hz. The engine
// clamps every field to its documented domain again before use
// (parameter-rules §2.4: range maxima are user limits, safety bounds
// are separate).
struct Params
{
    double preDelayMs = 20.0;
    double earlyGainLin = 0.251188643150958; // -12 dB
    double edge01 = 0.5;
    double wash01 = 0.5;
    double decay01 = 0.55;
    double size01 = 0.5;
    double dampHigh01 = 0.45;
    double dampMid01 = 0.30;
    double dampLow01 = 0.20;
    double harmonics01 = 0.0;
    double modDepth01 = 0.35;
    double modRateHz = 0.4;
    double dryGainLin = 1.0;
    double wetGainLin = 0.5011872336272722; // -6 dB
    std::uint32_t cardMask = 0;
};

// Morph factor indices (single definition, DESIGN.md §6).
enum MorphIndex : int
{
    kMorphSize = 0,
    kMorphWashAdd,
    kMorphDampHighAdd,
    kMorphDampLowAdd,
    kMorphModMul,
    kMorphErTimeMul,
    kMorphEdgeAdd,
    kMorphDecayMul,
    kNumMorph
};

struct CardFactors
{
    double sizeMul;
    double washAdd;
    double dampHighAdd;
    double dampLowAdd;
    double modMul;
    double erTimeMul;
    double edgeAdd;
    double decayMul;
};

// DESIGN table, January..December in the strip's left-to-right order
// (Matsu, Ume, Sakura, Fuji, Ayame, Botan, Hagi, Susuki, Kiku,
// Momiji, Yanagi, Kiri). Rows for January (tight FDN, lifted HF
// damping, crisp ER), November (open diffusers, deep modulation,
// dark tail), August (long saturated tail) and October (tight dry
// ER) realise the prose description literally; the remaining rows
// apply the same seasonal reasoning and are recorded here as the
// design decision parameter-rules §1 [DESIGN] requires.
inline constexpr std::array<CardFactors, 12> kCardFactors {{
    { 0.82, -0.05, -0.25,  0.00, 0.70, 0.90,  0.20, 0.80 }, // Jan  Matsu (pine)
    { 0.90,  0.00, -0.10,  0.05, 0.80, 0.95,  0.10, 0.90 }, // Feb  Ume (plum)
    { 1.00,  0.10,  0.00,  0.00, 1.00, 1.00,  0.00, 1.00 }, // Mar  Sakura (cherry)
    { 1.05,  0.15,  0.05,  0.00, 1.30, 1.05, -0.05, 1.10 }, // Apr  Fuji (wisteria)
    { 0.95,  0.00, -0.05,  0.10, 0.90, 0.95,  0.05, 0.95 }, // May  Ayame (iris)
    { 1.10,  0.05,  0.10,  0.10, 1.00, 1.05, -0.10, 1.10 }, // Jun  Botan (peony)
    { 1.05,  0.10,  0.00, -0.05, 1.20, 1.00,  0.00, 1.05 }, // Jul  Hagi (bush clover)
    { 1.30,  0.10,  0.15,  0.00, 1.25, 1.10, -0.10, 1.60 }, // Aug  Susuki (pampas)
    { 1.15,  0.00, -0.05,  0.05, 1.10, 1.00,  0.05, 1.15 }, // Sep  Kiku (chrysanthemum)
    { 0.90, -0.05,  0.05,  0.00, 1.00, 0.82,  0.10, 0.90 }, // Oct  Momiji (maple)
    { 1.20,  0.35,  0.30,  0.10, 1.70, 1.10, -0.20, 1.20 }, // Nov  Yanagi (willow)
    { 1.00,  0.00, -0.15, -0.05, 0.90, 1.00,  0.05, 1.00 }, // Dec  Kiri (paulownia)
}};

// Mean of the active cards' rows; neutral row when none is active.
// "Draw one card" and "collage several" are the same code path.
inline std::array<double, kNumMorph> morphForMask(std::uint32_t mask)
{
    std::array<double, kNumMorph> out { 1.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0 };
    if (mask == 0)
        return out;

    std::array<double, kNumMorph> sum { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
    double count = 0.0;
    for (int i = 0; i < 12; ++i)
    {
        if ((mask & (1u << static_cast<unsigned>(i))) == 0)
            continue;
        const auto& f = kCardFactors[static_cast<size_t>(i)];
        sum[kMorphSize] += f.sizeMul;
        sum[kMorphWashAdd] += f.washAdd;
        sum[kMorphDampHighAdd] += f.dampHighAdd;
        sum[kMorphDampLowAdd] += f.dampLowAdd;
        sum[kMorphModMul] += f.modMul;
        sum[kMorphErTimeMul] += f.erTimeMul;
        sum[kMorphEdgeAdd] += f.edgeAdd;
        sum[kMorphDecayMul] += f.decayMul;
        count += 1.0;
    }
    if (count <= 0.0)
        return out;
    for (auto& v : sum)
        v /= count;
    out[kMorphSize] = clampRange(sum[kMorphSize], 0.7, 1.45);
    out[kMorphWashAdd] = clampRange(sum[kMorphWashAdd], -0.3, 0.3);
    out[kMorphDampHighAdd] = clampRange(sum[kMorphDampHighAdd], -0.4, 0.4);
    out[kMorphDampLowAdd] = clampRange(sum[kMorphDampLowAdd], -0.4, 0.4);
    out[kMorphModMul] = clampRange(sum[kMorphModMul], 0.4, 2.0);
    out[kMorphErTimeMul] = clampRange(sum[kMorphErTimeMul], 0.75, 1.25);
    out[kMorphEdgeAdd] = clampRange(sum[kMorphEdgeAdd], -0.3, 0.3);
    out[kMorphDecayMul] = clampRange(sum[kMorphDecayMul], 0.5, 2.0);
    return out;
}

// Target RT60 seconds for a Decay fraction and card decay multiplier
// (DESIGN.md §5). Also the source of getTailLengthSeconds().
inline double rt60Seconds(double decay01, double decayMul)
{
    const double rt = 0.4 * std::pow(50.0, clampRange(decay01, 0.0, 1.0))
        * clampRange(decayMul, 0.5, 2.0);
    return clampRange(rt, 0.2, 20.0);
}

template <typename Sample>
class Engine
{
public:
    static constexpr int kNumLines = 16;
    static constexpr int kNumErTaps = 24;
    static constexpr int kNumAllpass = 4;

    // 16 mutually prime lengths @44.1 kHz (35.1..74.2 ms); distinct
    // primes are pairwise coprime, breaking comb alignment.
    static constexpr std::array<int, kNumLines> kBasePrimes {{
        1549, 1663, 1777, 1889, 2011, 2129, 2239, 2357,
        2467, 2579, 2699, 2819, 2927, 3041, 3163, 3271
    }};
    static constexpr std::array<int, kNumAllpass> kAllpassPrimes {{ 337, 401, 461, 557 }};
    // Uneven early-reflection times in ms (first/second-order bounces).
    static constexpr std::array<double, kNumErTaps> kErTimesMs {{
        3.1, 5.7, 7.9, 11.3, 13.7, 17.9, 21.3, 24.7,
        28.1, 32.9, 36.7, 41.3, 45.7, 49.3, 53.9, 58.7,
        63.1, 67.9, 72.3, 76.7, 81.3, 85.9, 90.7, 95.3
    }};

    Engine() { buildHadamard(); }

    // Allocates every ring (the only allocation site) and snaps all
    // smoothers to `initial`. Safe to call again on rate/layout
    // change; leaves the engine silent and deterministic.
    void prepare(double sampleRate, const Params& initial)
    {
        sampleRate_ = clampRange(sampleRate, 8000.0, 768000.0);
        const double sr = sampleRate_;
        invSr_ = 1.0 / sr;

        const double sizeMaxScale = 1.6 * 1.45; // Size 100% x card clamp
        fdnLen_ = static_cast<int>(std::ceil(0.0762 * sizeMaxScale * sr))
            + static_cast<int>(std::ceil(0.008 * sr)) + 8;
        for (auto& line : fdnBuf_)
            line.assign(static_cast<size_t>(fdnLen_), Sample(0));

        preDelayLen_ = static_cast<int>(std::ceil(0.200 * sr)) + 4;
        for (auto& buf : preDelayBuf_)
            buf.assign(static_cast<size_t>(preDelayLen_), Sample(0));

        erLen_ = static_cast<int>(std::ceil(0.121 * sr)) + 4;
        for (auto& buf : erBuf_)
            buf.assign(static_cast<size_t>(erLen_), Sample(0));

        for (int s = 0; s < kNumAllpass; ++s)
        {
            allpassLen_[static_cast<size_t>(s)] =
                std::max(1, static_cast<int>(std::lround(
                    static_cast<double>(kAllpassPrimes[static_cast<size_t>(s)]) * sr / 44100.0)));
            for (int ch = 0; ch < 2; ++ch)
            {
                allpassX_[ch][static_cast<size_t>(s)].assign(
                    static_cast<size_t>(allpassLen_[static_cast<size_t>(s)]), Sample(0));
                allpassY_[ch][static_cast<size_t>(s)].assign(
                    static_cast<size_t>(allpassLen_[static_cast<size_t>(s)]), Sample(0));
            }
        }

        buildErTaps();

        coeff20Hz_ = smootherCoeff(20.0);
        coeffGain_ = smootherCoeff(6.0);   // ~26 ms tau class
        coeffSlow_ = smootherCoeff(3.0);   // ~53 ms tau class

        dcCoeff_ = std::exp(-2.0 * kPi * 15.0 * invSr_);
        lpHighCoeff_ = onePoleCoeff(6500.0);
        lpMidCoeff_ = onePoleCoeff(900.0);
        lpLowCoeff_ = onePoleCoeff(160.0);

        for (int i = 0; i < kNumLines; ++i)
        {
            // Incommensurate LFO rate ratios (asynchronous drift).
            modRatio_[static_cast<size_t>(i)] = 0.71 + 0.173 * static_cast<double>(i)
                + 0.031 * std::sin(1.7 * static_cast<double>(i));
            modPhase_[static_cast<size_t>(i)] = std::fmod(0.61803398875 * static_cast<double>(i + 1), 1.0);
            modPhaseInit_[static_cast<size_t>(i)] = modPhase_[static_cast<size_t>(i)];
        }

        smPre_.coeff = coeff20Hz_;
        smEarly_.coeff = coeffGain_;
        smEdge_.coeff = coeffGain_;
        smWash_.coeff = coeffGain_;
        smSize_.coeff = coeffSlow_;
        smDampHigh_.coeff = coeffGain_;
        smDampMid_.coeff = coeffGain_;
        smDampLow_.coeff = coeffGain_;
        smHarmonics_.coeff = coeffGain_;
        smModDepth_.coeff = coeffGain_;
        smModRate_.coeff = coeffGain_;
        smDry_.coeff = coeffGain_;
        smWet_.coeff = coeffGain_;
        for (auto& m : smMorph_) m.coeff = coeffSlow_;
        for (auto& g : decayGain_) g.coeff = coeffSlow_;

        snapSmoothers(initial);
        zeroState();
    }

    // Returns the engine to the freshly-prepared state for the most
    // recent block's parameters (never the other way round).
    void reset()
    {
        snapSmoothers(current_);
        zeroState();
    }

    void processBlock(Sample* left, Sample* right, int numSamples, const Params& params)
    {
        if (left == nullptr || numSamples <= 0 || fdnBuf_[0].empty())
            return;
        const bool stereo = (right != nullptr);
        beginBlock(params);

        std::array<double, kNumLines> readValues {};
        std::array<double, kNumLines> filtered {};

        for (int n = 0; n < numSamples; ++n)
        {
            advanceSmoothers();

            const double inL = sanitiseInput(static_cast<double>(left[n]));
            const double inR = stereo ? sanitiseInput(static_cast<double>(right[n])) : inL;

            // Pre-delay (wet path only; dry stays direct, §DESIGN).
            const double preDelaySamples = smPre_.cur * 0.001 * sampleRate_;
            const double preL = writeAndReadLinear(preDelayBuf_[0], preDelayLen_, preWr_[0],
                                                   inL, preDelaySamples);
            const double preR = stereo
                ? writeAndReadLinear(preDelayBuf_[1], preDelayLen_, preWr_[1], inR, preDelaySamples)
                : preL;

            // Early reflections read the pre-delayed signal.
            const double erL = earlyReflections(0, preL);
            const double erR = stereo ? earlyReflections(1, preR) : erL;

            // Input diffusers, then mono sum into the FDN.
            const double washedL = diffuse(0, preL);
            const double washedR = stereo ? diffuse(1, preR) : washedL;
            const double fdnIn = stereo ? 0.5 * (washedL + washedR) : washedL;

            // FDN: read all lines first (no same-sample feedback).
            const double sizeScale = 0.6 * std::exp(kSizeLogRatio * smSize_.cur) * smMorph_[kMorphSize].cur;
            const double modSpanSamples = 3.0 * smModDepth_.cur * smMorph_[kMorphModMul].cur
                * 0.001 * sampleRate_;
            for (int i = 0; i < kNumLines; ++i)
            {
                const size_t li = static_cast<size_t>(i);
                modPhase_[li] += smModRate_.cur * modRatio_[li] * invSr_;
                if (modPhase_[li] >= 1.0)
                    modPhase_[li] -= std::floor(modPhase_[li]);
                const double ph = modPhase_[li];
                const double wave = clampRange(
                    (std::sin(2.0 * kPi * ph) + 0.3 * std::sin(2.0 * kPi * 2.7 * ph + 1.3)) / 1.3,
                    -1.0, 1.0);
                double delay = static_cast<double>(kBasePrimes[li]) * inv44100 * sampleRate_
                    * sizeScale + wave * modSpanSamples;
                delay = clampRange(delay, 2.0, static_cast<double>(fdnLen_ - 3));
                readValues[li] = sanitiseState(
                    readCubicClamped(fdnBuf_[li], fdnWr_[li], delay), 2.0);
            }

            const double dampHigh = clampRange(smDampHigh_.cur + smMorph_[kMorphDampHighAdd].cur, 0.0, 1.0);
            const double dampLow = clampRange(smDampLow_.cur + smMorph_[kMorphDampLowAdd].cur, 0.0, 1.0);
            const double harmK = smHarmonics_.cur <= 1.0e-6 ? 0.0 : 1.0 + 4.0 * smHarmonics_.cur;

            for (int i = 0; i < kNumLines; ++i)
            {
                const size_t li = static_cast<size_t>(i);
                double x = readValues[li];

                // In-loop DC blocker (15 Hz class), circulating only.
                double dc = dcCoeff_ * (dcY_[li] + x - dcX_[li]);
                dcX_[li] = x;
                dcY_[li] = sanitiseState(dc, 2.0);
                x = dcY_[li];

                // LOW trim: convex blend toward the HP complement.
                double lpLow = lpLow_[li] + lpLowCoeff_ * (x - lpLow_[li]);
                lpLow_[li] = sanitiseState(lpLow, 2.0);
                x = x - dampLow * lpLow_[li];

                // MID absorption: convex blend toward the 900 Hz LP.
                double lpMid = lpMid_[li] + lpMidCoeff_ * (x - lpMid_[li]);
                lpMid_[li] = sanitiseState(lpMid, 2.0);
                x = (1.0 - smDampMid_.cur) * x + smDampMid_.cur * lpMid_[li];

                // HIGH absorption: convex blend toward the 6.5 kHz LP.
                double lpHigh = lpHigh_[li] + lpHighCoeff_ * (x - lpHigh_[li]);
                lpHigh_[li] = sanitiseState(lpHigh, 2.0);
                x = (1.0 - dampHigh) * x + dampHigh * lpHigh_[li];

                // Decay gain, then the bounded feedback product:
                // mineral saturator (exact identity at 0 %) followed
                // by the mandatory safety soft-clipper (ceiling 0.5).
                double product = x * decayGain_[li].cur;
                if (harmK > 0.0)
                    product = std::tanh(product * harmK) / harmK;
                product = 0.5 * std::tanh(product * 2.0);
                filtered[li] = sanitiseState(product, 0.5);
            }

            // Hadamard scattering (energy preserving) + injection.
            for (int i = 0; i < kNumLines; ++i)
            {
                double sum = 0.0;
                for (int j = 0; j < kNumLines; ++j)
                    sum += static_cast<double>(hadamard_[static_cast<size_t>(i * kNumLines + j)])
                        * filtered[static_cast<size_t>(j)];
                const double mixed = 0.25 * sum;
                const double inject = 0.25 * static_cast<double>(hadamard_[static_cast<size_t>(2 * kNumLines + i)])
                    * fdnIn;
                const double stored = clampBounded(mixed + inject, 2.0);
                auto& buf = fdnBuf_[static_cast<size_t>(i)];
                buf[fdnWr_[static_cast<size_t>(i)]] = static_cast<Sample>(stored);
                fdnWr_[static_cast<size_t>(i)] = (fdnWr_[static_cast<size_t>(i)] + 1) % static_cast<size_t>(fdnLen_);
            }

            const double fdnOutL = outputTap(0, readValues);
            const double wetL = erL * smEarly_.cur + fdnOutL;
            double outL = smDry_.cur * inL + smWet_.cur * wetL;
            left[n] = static_cast<Sample>(finalClamp(outL));

            if (stereo)
            {
                const double fdnOutR = outputTap(1, readValues);
                const double wetR = erR * smEarly_.cur + fdnOutR;
                double outR = smDry_.cur * inR + smWet_.cur * wetR;
                right[n] = static_cast<Sample>(finalClamp(outR));
            }
        }
    }

    double sampleRate() const noexcept { return sampleRate_; }

private:
    struct Smoother
    {
        double cur = 0.0;
        double tgt = 0.0;
        double coeff = 0.0;
        void snap(double v) noexcept { cur = tgt = v; }
        void advance() noexcept
        {
            cur += coeff * (tgt - cur);
            if (cur > tgt - 1.0e-12 && cur < tgt + 1.0e-12)
                cur = tgt;
        }
    };

    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double inv44100 = 1.0 / 44100.0;
    static constexpr double kSizeLogRatio = 0.9808292530117262; // ln(1.6/0.6)

    static double sanitiseInput(double v)
    {
        if (!(v >= -1.0e30 && v <= 1.0e30))
            return 0.0; // NaN/Inf (comparisons false even under /fp:fast for the range test's intent)
        return clampRange(v, -2.0, 2.0);
    }

    static double finalClamp(double v)
    {
        if (v >= -2.0 && v <= 2.0)
            return v;
        if (v > 2.0)
            return 2.0;
        if (v < -2.0)
            return -2.0;
        return 0.0; // NaN safety: comparisons above were all false
    }

    double smootherCoeff(double cutoffHz) const noexcept
    {
        return 1.0 - std::exp(-2.0 * kPi * cutoffHz * invSr_);
    }
    double onePoleCoeff(double cutoffHz) const noexcept
    {
        const double f = std::min(cutoffHz, 0.45 * sampleRate_);
        return 1.0 - std::exp(-2.0 * kPi * f * invSr_);
    }

    void buildHadamard() noexcept
    {
        for (int i = 0; i < kNumLines; ++i)
            for (int j = 0; j < kNumLines; ++j)
            {
                int bits = i & j;
                int parity = 0;
                while (bits != 0) { parity ^= (bits & 1); bits >>= 1; }
                hadamard_[static_cast<size_t>(i * kNumLines + j)] = parity == 0 ? 1 : -1;
            }
    }

    void buildErTaps() noexcept
    {
        double sum = 0.0;
        for (int i = 0; i < kNumErTaps; ++i)
        {
            const double g = std::pow(0.82, static_cast<double>(i));
            erGainRaw_[static_cast<size_t>(i)] = g;
            sum += g;
            const double pan = std::sin(2.39996322972865332 * static_cast<double>(i + 1));
            erPan_[static_cast<size_t>(i)] = pan;
            const double angle = (pan + 1.0) * kPi * 0.25;
            erWL_[static_cast<size_t>(i)] = std::cos(angle);
            erWR_[static_cast<size_t>(i)] = std::sin(angle);
            erItdMs_[static_cast<size_t>(i)] = pan * 0.6;
        }
        for (int i = 0; i < kNumErTaps; ++i)
            erGain_[static_cast<size_t>(i)] = erGainRaw_[static_cast<size_t>(i)] / sum;
    }

    static Params clampParams(const Params& p)
    {
        Params q = p;
        q.preDelayMs = clampRange(q.preDelayMs, 0.0, 200.0);
        q.earlyGainLin = clampRange(q.earlyGainLin, 0.0, 1.0);
        q.edge01 = clampRange(q.edge01, 0.0, 1.0);
        q.wash01 = clampRange(q.wash01, 0.0, 1.0);
        q.decay01 = clampRange(q.decay01, 0.0, 1.0);
        q.size01 = clampRange(q.size01, 0.0, 1.0);
        q.dampHigh01 = clampRange(q.dampHigh01, 0.0, 1.0);
        q.dampMid01 = clampRange(q.dampMid01, 0.0, 1.0);
        q.dampLow01 = clampRange(q.dampLow01, 0.0, 1.0);
        q.harmonics01 = clampRange(q.harmonics01, 0.0, 1.0);
        q.modDepth01 = clampRange(q.modDepth01, 0.0, 1.0);
        q.modRateHz = clampRange(q.modRateHz, 0.05, 8.0);
        q.dryGainLin = clampRange(q.dryGainLin, 0.0, 1.9952623149688795); // +6 dB
        q.wetGainLin = clampRange(q.wetGainLin, 0.0, 1.9952623149688795);
        q.cardMask &= 0xFFFu;
        return q;
    }

    void snapSmoothers(const Params& raw)
    {
        current_ = clampParams(raw);
        const auto morph = morphForMask(current_.cardMask);
        smPre_.snap(current_.preDelayMs);
        smEarly_.snap(current_.earlyGainLin);
        smEdge_.snap(current_.edge01);
        smWash_.snap(current_.wash01);
        smSize_.snap(current_.size01);
        smDampHigh_.snap(current_.dampHigh01);
        smDampMid_.snap(current_.dampMid01);
        smDampLow_.snap(current_.dampLow01);
        smHarmonics_.snap(current_.harmonics01);
        smModDepth_.snap(current_.modDepth01);
        smModRate_.snap(current_.modRateHz);
        smDry_.snap(current_.dryGainLin);
        smWet_.snap(current_.wetGainLin);
        for (int m = 0; m < kNumMorph; ++m)
            smMorph_[static_cast<size_t>(m)].snap(morph[static_cast<size_t>(m)]);
        computeDecayGainTargets(current_, morph);
        for (int i = 0; i < kNumLines; ++i)
            decayGain_[static_cast<size_t>(i)].snap(decayGainTgt_[static_cast<size_t>(i)]);
    }

    void computeDecayGainTargets(const Params& p, const std::array<double, kNumMorph>& morph)
    {
        const double rt = rt60Seconds(p.decay01, morph[kMorphDecayMul]);
        const double sizeScale = 0.6 * std::exp(kSizeLogRatio * p.size01) * morph[kMorphSize];
        for (int i = 0; i < kNumLines; ++i)
        {
            const double delaySec = static_cast<double>(kBasePrimes[static_cast<size_t>(i)])
                * inv44100 * sizeScale;
            const double g = std::pow(10.0, -3.0 * delaySec / rt);
            decayGainTgt_[static_cast<size_t>(i)] = clampRange(g, 0.0, 0.98);
        }
    }

    void beginBlock(const Params& raw)
    {
        current_ = clampParams(raw);
        const auto morph = morphForMask(current_.cardMask);
        smPre_.tgt = current_.preDelayMs;
        smEarly_.tgt = current_.earlyGainLin;
        smEdge_.tgt = current_.edge01;
        smWash_.tgt = current_.wash01;
        smSize_.tgt = current_.size01;
        smDampHigh_.tgt = current_.dampHigh01;
        smDampMid_.tgt = current_.dampMid01;
        smDampLow_.tgt = current_.dampLow01;
        smHarmonics_.tgt = current_.harmonics01;
        smModDepth_.tgt = current_.modDepth01;
        smModRate_.tgt = current_.modRateHz;
        smDry_.tgt = current_.dryGainLin;
        smWet_.tgt = current_.wetGainLin;
        for (int m = 0; m < kNumMorph; ++m)
            smMorph_[static_cast<size_t>(m)].tgt = morph[static_cast<size_t>(m)];
        computeDecayGainTargets(current_, morph);
    }

    void advanceSmoothers()
    {
        // Once per sample for the whole block position (shared across
        // channels): block-size partitions cannot restart ramps.
        smPre_.advance();
        smEarly_.advance();
        smEdge_.advance();
        smWash_.advance();
        smSize_.advance();
        smDampHigh_.advance();
        smDampMid_.advance();
        smDampLow_.advance();
        smHarmonics_.advance();
        smModDepth_.advance();
        smModRate_.advance();
        smDry_.advance();
        smWet_.advance();
        for (auto& m : smMorph_)
            m.advance();
        for (int i = 0; i < kNumLines; ++i)
        {
            auto& g = decayGain_[static_cast<size_t>(i)];
            g.tgt = decayGainTgt_[static_cast<size_t>(i)];
            g.advance();
        }
    }

    void zeroState() noexcept
    {
        for (auto& buf : preDelayBuf_) std::fill(buf.begin(), buf.end(), Sample(0));
        for (auto& buf : erBuf_) std::fill(buf.begin(), buf.end(), Sample(0));
        for (auto& buf : fdnBuf_) std::fill(buf.begin(), buf.end(), Sample(0));
        for (int ch = 0; ch < 2; ++ch)
            for (int s = 0; s < kNumAllpass; ++s)
            {
                std::fill(allpassX_[ch][static_cast<size_t>(s)].begin(), allpassX_[ch][static_cast<size_t>(s)].end(), Sample(0));
                std::fill(allpassY_[ch][static_cast<size_t>(s)].begin(), allpassY_[ch][static_cast<size_t>(s)].end(), Sample(0));
                allpassWr_[ch][static_cast<size_t>(s)] = 0;
            }
        preWr_ = { 0, 0 };
        erWr_ = { 0, 0 };
        fdnWr_.fill(0);
        dcX_.fill(0.0); dcY_.fill(0.0);
        lpLow_.fill(0.0); lpMid_.fill(0.0); lpHigh_.fill(0.0);
        for (auto& row : erLp_) row.fill(0.0);
        modPhase_ = modPhaseInit_;
    }

    static int wrapIndex(long long idx, int len) noexcept
    {
        long long m = idx % static_cast<long long>(len);
        if (m < 0)
            m += len;
        return static_cast<int>(m);
    }

    // Write-then-read ring convention: wr is the next write slot, so
    // delay 0 is the sample just written.
    double writeAndReadLinear(std::vector<Sample>& buf, int len, size_t& wr, double in, double delaySamples)
    {
        buf[wr] = static_cast<Sample>(clampBounded(in, 2.0));
        const double d = clampRange(delaySamples, 0.0, static_cast<double>(len - 1));
        const double centre = static_cast<double>(wr) - d;
        const long long base = static_cast<long long>(std::floor(centre));
        const double frac = centre - static_cast<double>(base);
        const double s0 = static_cast<double>(buf[static_cast<size_t>(wrapIndex(base, len))]);
        const double s1 = static_cast<double>(buf[static_cast<size_t>(wrapIndex(base + 1, len))]);
        const double y = s0 * (1.0 - frac) + s1 * frac;
        wr = (wr + 1) % static_cast<size_t>(len);
        return y;
    }

    double readCubicClamped(const std::vector<Sample>& buf, size_t wr, double delaySamples) const noexcept
    {
        const int len = fdnLen_;
        const double centre = static_cast<double>(wr) - 1.0 - delaySamples;
        const long long base = static_cast<long long>(std::floor(centre));
        const double t = centre - static_cast<double>(base);
        double w0 = -t * (t - 1.0) * (t - 2.0) / 6.0;
        double w1 = (t + 1.0) * (t - 1.0) * (t - 2.0) / 2.0;
        double w2 = -(t + 1.0) * t * (t - 2.0) / 2.0;
        double w3 = (t + 1.0) * t * (t - 1.0) / 6.0;
        // Non-boosting safeguard (DESIGN.md §4): clamp negative lobes
        // and renormalise, turning the kernel into a convex mix.
        w0 = std::max(0.0, w0); w1 = std::max(0.0, w1);
        w2 = std::max(0.0, w2); w3 = std::max(0.0, w3);
        const double sum = w0 + w1 + w2 + w3;
        const auto at = [&](long long idx) {
            return static_cast<double>(buf[static_cast<size_t>(wrapIndex(idx, len))]);
        };
        if (!(sum > 1.0e-12))
        {
            const double s0 = at(base);
            const double s1 = at(base + 1);
            return s0 * (1.0 - t) + s1 * t;
        }
        const double inv = 1.0 / sum;
        return (w0 * at(base - 1) + w1 * at(base) + w2 * at(base + 1) + w3 * at(base + 2)) * inv;
    }

    double readLinear(const std::vector<Sample>& buf, int len, size_t wr, double delaySamples) const noexcept
    {
        const double d = clampRange(delaySamples, 0.0, static_cast<double>(len - 1));
        const double centre = static_cast<double>(wr) - 1.0 - d;
        const long long base = static_cast<long long>(std::floor(centre));
        const double frac = centre - static_cast<double>(base);
        const double s0 = static_cast<double>(buf[static_cast<size_t>(wrapIndex(base, len))]);
        const double s1 = static_cast<double>(buf[static_cast<size_t>(wrapIndex(base + 1, len))]);
        return s0 * (1.0 - frac) + s1 * frac;
    }

    double allpassStage(int ch, int stage, double x, double g)
    {
        const size_t si = static_cast<size_t>(stage);
        const int len = allpassLen_[si];
        size_t& wr = allpassWr_[ch][si];
        const long long pos = static_cast<long long>(wr) - len;
        const double xd = static_cast<double>(allpassX_[ch][si][static_cast<size_t>(wrapIndex(pos, len))]);
        const double yd = static_cast<double>(allpassY_[ch][si][static_cast<size_t>(wrapIndex(pos, len))]);
        const double y = -g * x + xd + g * yd;
        const double ys = clampBounded(y, 2.0);
        allpassX_[ch][si][wr] = static_cast<Sample>(clampBounded(x, 2.0));
        allpassY_[ch][si][wr] = static_cast<Sample>(ys);
        wr = (wr + 1) % static_cast<size_t>(len);
        return ys;
    }

    double diffuse(int ch, double x)
    {
        const double w = clampRange(smWash_.cur + smMorph_[kMorphWashAdd].cur, 0.0, 1.0);
        if (w <= 1.0e-9)
        {
            // Exact dry by branch; keep the all-pass states tracking
            // the input so raising Wash later has no stale transient.
            double v = x;
            for (int s = 0; s < kNumAllpass; ++s)
                v = allpassStage(ch, s, v, 0.15);
            return x;
        }
        const double g = 0.15 + 0.60 * w;
        double v = x;
        for (int s = 0; s < kNumAllpass; ++s)
            v = allpassStage(ch, s, v, g);
        return (1.0 - w) * x + w * v;
    }

    double earlyReflections(int ch, double preDelayed)
    {
        // Write current sample, then sum taps (min tap 3.1 ms > 0, so
        // no same-sample comb path exists).
        auto& buf = erBuf_[static_cast<size_t>(ch)];
        buf[erWr_[static_cast<size_t>(ch)]] =
            static_cast<Sample>(clampBounded(preDelayed, 2.0));
        const size_t wr = erWr_[static_cast<size_t>(ch)];
        erWr_[static_cast<size_t>(ch)] = (wr + 1) % static_cast<size_t>(erLen_);

        const double edgeEff = clampRange(smEdge_.cur + smMorph_[kMorphEdgeAdd].cur, 0.0, 1.0);
        const double fcMax = std::min(16000.0, 0.45 * sampleRate_);
        const double fc = 1200.0 * std::pow(std::max(1200.0, fcMax) / 1200.0, edgeEff);
        const double coeff = onePoleCoeff(fc);
        const double erTimeMul = smMorph_[kMorphErTimeMul].cur;

        double sum = 0.0;
        for (int i = 0; i < kNumErTaps; ++i)
        {
            const size_t ti = static_cast<size_t>(i);
            const double itd = (ch == 1 ? erItdMs_[ti] : -erItdMs_[ti]);
            const double delaySamples = (kErTimesMs[ti] * erTimeMul + itd) * 0.001 * sampleRate_;
            const double tap = readLinear(buf, erLen_, (wr + 1) % static_cast<size_t>(erLen_), delaySamples);
            double& state = erLp_[static_cast<size_t>(ch)][ti];
            double lp = state + coeff * (tap - state);
            state = sanitiseState(lp, 2.0);
            const double weight = (ch == 1 ? erWR_[ti] : erWL_[ti]);
            sum += erGain_[ti] * weight * state;
        }
        return sum;
    }

    double outputTap(int row, const std::array<double, kNumLines>& readValues) const noexcept
    {
        double sum = 0.0;
        for (int j = 0; j < kNumLines; ++j)
            sum += static_cast<double>(hadamard_[static_cast<size_t>(row * kNumLines + j)])
                * readValues[static_cast<size_t>(j)];
        // Documented readout gain x3 (DESIGN.md gain map): compensates
        // the 1/4 injection/readout dilution of the 16-line network so
        // sustained programme reaches a musical wet level. This gain
        // is outside the feedback loop and cannot affect stability;
        // the final [-2, 2] clamp still bounds the output.
        return 0.75 * sum;
    }

    double sampleRate_ = 44100.0;
    double invSr_ = 1.0 / 44100.0;
    double coeff20Hz_ = 0.0;
    double coeffGain_ = 0.0;
    double coeffSlow_ = 0.0;
    double dcCoeff_ = 0.0;
    double lpHighCoeff_ = 0.0;
    double lpMidCoeff_ = 0.0;
    double lpLowCoeff_ = 0.0;

    Params current_ {};

    Smoother smPre_, smEarly_, smEdge_, smWash_, smSize_;
    Smoother smDampHigh_, smDampMid_, smDampLow_, smHarmonics_;
    Smoother smModDepth_, smModRate_, smDry_, smWet_;
    std::array<Smoother, kNumMorph> smMorph_ {};
    std::array<Smoother, kNumLines> decayGain_ {};
    std::array<double, kNumLines> decayGainTgt_ {};

    std::array<std::vector<Sample>, 2> preDelayBuf_ {};
    std::array<std::vector<Sample>, 2> erBuf_ {};
    std::array<std::vector<Sample>, kNumLines> fdnBuf_ {};
    std::array<std::array<std::vector<Sample>, kNumAllpass>, 2> allpassX_ {};
    std::array<std::array<std::vector<Sample>, kNumAllpass>, 2> allpassY_ {};

    int preDelayLen_ = 0;
    int erLen_ = 0;
    int fdnLen_ = 0;
    std::array<int, kNumAllpass> allpassLen_ {};
    std::array<size_t, 2> preWr_ { 0, 0 };
    std::array<size_t, 2> erWr_ { 0, 0 };
    std::array<size_t, kNumLines> fdnWr_ {};
    std::array<std::array<size_t, kNumAllpass>, 2> allpassWr_ {};

    std::array<double, kNumLines> dcX_ {};
    std::array<double, kNumLines> dcY_ {};
    std::array<double, kNumLines> lpLow_ {};
    std::array<double, kNumLines> lpMid_ {};
    std::array<double, kNumLines> lpHigh_ {};
    std::array<std::array<double, kNumErTaps>, 2> erLp_ {};

    std::array<double, kNumLines> modPhase_ {};
    std::array<double, kNumLines> modPhaseInit_ {};
    std::array<double, kNumLines> modRatio_ {};
    std::array<int, kNumLines * kNumLines> hadamard_ {};

    std::array<double, kNumErTaps> erGainRaw_ {};
    std::array<double, kNumErTaps> erGain_ {};
    std::array<double, kNumErTaps> erPan_ {};
    std::array<double, kNumErTaps> erWL_ {};
    std::array<double, kNumErTaps> erWR_ {};
    std::array<double, kNumErTaps> erItdMs_ {};
};

} // namespace yoin
