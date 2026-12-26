#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

// Bitwise sanity test for doubles (safe under /fp:fast, AGENTS.md §7):
// false for NaN, Inf, and magnitudes >= 128.
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 })
        < std::uint64_t { 0x4060000000000000 };
}

// Range-check clamp, never isnan/isinf: NaN fails both comparisons and
// becomes 0; only finite magnitudes in [-2, 2] pass through unchanged.
inline double clampSafe(double x) noexcept
{
    if (x >= -2.0 && x <= 2.0)
        return x;
    if (x > 2.0)
        return 2.0;
    if (x < -2.0)
        return -2.0;
    return 0.0;
}

inline double sanitiseInput(double x) noexcept
{
    if (! (x >= -100.0 && x <= 100.0))
        return 0.0;
    return juce::jlimit(-2.0, 2.0, x);
}

inline double clamp01(double x) noexcept
{
    return juce::jlimit(0.0, 1.0, x);
}

// Physical-unit control snapshot, read once per block from the cached raw
// atomic parameter values. Ranges/defaults live in the parameter objects.
struct Controls
{
    double predelayMs = 12.0;
    double earlyLevel = 0.35;
    double edge = 0.5;
    double wash = 0.65;
    double decaySec = 2.8;
    double sizePct = 100.0;
    double dampHigh = 0.45;
    double dampMid = 0.20;
    double dampLow = 0.15;
    double harmonics = 0.15;
    double modDepth = 0.25;
    double modRateHz = 0.35;
    double dry = 1.0;
    double wet = 0.80;
    int cardIndex = 0;
};

struct CardDef
{
    double lenScale;
    double earlyScale;
    double washAdd;
    double dampHighAdd;
    double dampMidAdd;
    double dampLowAdd;
    double modMul;
    double harmAdd;
};

// Twelve Cards macro-topology table (DESIGN.md §5). Adds clamp in the DSP.
constexpr std::array<CardDef, 12> kCards {{
    { 0.88, 0.80, -0.10, -0.25, -0.05, -0.05, 0.6, 0.00 }, // 01 Matsu
    { 0.92, 0.90, -0.05, -0.10,  0.00, -0.02, 0.8, 0.02 }, // 02 Ume
    { 1.00, 1.00,  0.05,  0.00,  0.00,  0.00, 1.0, 0.05 }, // 03 Sakura
    { 1.02, 1.05,  0.15,  0.05,  0.05,  0.03, 1.2, 0.05 }, // 04 Fuji
    { 0.98, 0.95,  0.10,  0.02,  0.08,  0.02, 1.1, 0.03 }, // 05 Ayame
    { 1.08, 1.10,  0.10,  0.08,  0.05,  0.08, 0.9, 0.12 }, // 06 Botan
    { 1.04, 1.00,  0.05,  0.10,  0.08,  0.05, 1.3, 0.06 }, // 07 Hagi
    { 1.12, 1.15,  0.20,  0.12,  0.10,  0.10, 1.4, 0.15 }, // 08 Susuki
    { 1.06, 1.10,  0.08,  0.05,  0.12,  0.06, 1.0, 0.08 }, // 09 Kiku
    { 0.95, 0.85,  0.00,  0.05,  0.10,  0.08, 1.2, 0.08 }, // 10 Momiji
    { 1.05, 1.20,  0.35,  0.30,  0.15,  0.20, 2.0, 0.10 }, // 11 Yanagi
    { 1.10, 1.10,  0.12,  0.15,  0.08,  0.12, 0.9, 0.18 }, // 12 Kiri
}};

// Deterministic integer hash for per-line card ratios/signs (prepare-time
// table generation only; no rand() anywhere near the audio thread).
inline std::uint32_t hash32(int card, int line) noexcept
{
    std::uint32_t x = 0x9e3779b9u * static_cast<std::uint32_t>(card + 1)
        + 0x85ebca6bu * static_cast<std::uint32_t>(line + 1)
        + 0x27d4eb2fu;
    x ^= x >> 13;
    x *= 0x5bd1e995u;
    x ^= x >> 15;
    return x;
}

inline double cardLineRatio(int card, int line) noexcept
{
    const double h = static_cast<double>(hash32(card, line) >> 8) / 16777216.0;
    return kCards[static_cast<size_t>(card)].lenScale * (0.92 + 0.16 * h);
}

inline double cardFlipSign(int card, int line) noexcept
{
    return ((hash32(card, line + 32) >> 7) & 1u) != 0u ? -1.0 : 1.0;
}

inline int clampCardIndex(int index) noexcept
{
    return juce::jlimit(0, 11, index);
}

// Per-sample one-pole smoother with double state (realtime-safety-rules:
// recursive state stays double; advanced once per sample, never per block).
struct OnePole
{
    double value = 0.0;
    double target = 0.0;
    double coef = 0.0;

    void initialise(double v, double coefficient) noexcept
    {
        value = target = v;
        coef = coefficient;
    }

    void setCoefficient(double coefficient) noexcept { coef = coefficient; }
    void setTarget(double t) noexcept { target = t; }

    double next() noexcept
    {
        value += (target - value) * coef;
        return value;
    }
};

inline double coefficientForTau(double tauSeconds, double sampleRate) noexcept
{
    const double c = 1.0 - std::exp(-1.0 / (tauSeconds * sampleRate));
    return juce::jlimit(0.0, 1.0, c);
}

} // namespace

// ===========================================================================
// YoinEngine — 24-tap early lattice + Schroeder diffusers + 16-line mutual-
// prime FDN with Hadamard scattering, in-loop 3-band damping, asynchronous
// modulation, and Mineral soft-clip. See DESIGN.md §§2–3 for the safety case.
// ===========================================================================
template <typename SampleType>
class YoinEngine
{
public:
    void prepare(double newSampleRate, const Controls& initial)
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        const double rateScale = sampleRate / 44100.0;

        preCap = static_cast<int>(std::ceil(0.200 * sampleRate)) + 4;
        preRingL.assign(static_cast<size_t>(preCap), SampleType(0));
        preRingR.assign(static_cast<size_t>(preCap), SampleType(0));
        preWrite = 0;

        earlyCap = static_cast<int>(std::ceil(0.210 * sampleRate)) + 4;
        earlyRingL.assign(static_cast<size_t>(earlyCap), SampleType(0));
        earlyRingR.assign(static_cast<size_t>(earlyCap), SampleType(0));
        earlyWrite = 0;
        buildEarlyTaps();

        for (auto& line : fdnRings)
            line.assign(static_cast<size_t>(fdnCapacity()), SampleType(0));
        fdnWrites.fill(0);

        for (int ch = 0; ch < 2; ++ch)
        {
            for (int stage = 0; stage < kNumDiffusers; ++stage)
            {
                auto& diffuser = diffusers[static_cast<size_t>(ch)][static_cast<size_t>(stage)];
                const double delay = kDiffuserDelays[static_cast<size_t>(ch)][static_cast<size_t>(stage)] * rateScale;
                const int cap = static_cast<int>(std::ceil(delay)) + 4;
                diffuser.delaySamples = delay;
                diffuser.write = 0;
                diffuser.inRing.assign(static_cast<size_t>(cap), SampleType(0));
                diffuser.outRing.assign(static_cast<size_t>(cap), SampleType(0));
            }
        }

        dcCoeff = std::exp(-kTwoPi * 15.0 / sampleRate);

        const double fastCoef = coefficientForTau(0.020, sampleRate);
        predelaySm.initialise(initial.predelayMs, fastCoef);
        earlyLevelSm.initialise(initial.earlyLevel, fastCoef);
        edgeSm.initialise(initial.edge, fastCoef);
        washSm.initialise(initial.wash, fastCoef);
        decayRtSm.initialise(initial.decaySec, coefficientForTau(0.050, sampleRate));
        sizeSm.initialise(initial.sizePct, coefficientForTau(0.050, sampleRate));
        dampHighSm.initialise(initial.dampHigh, fastCoef);
        dampMidSm.initialise(initial.dampMid, fastCoef);
        dampLowSm.initialise(initial.dampLow, fastCoef);
        harmonicsSm.initialise(initial.harmonics, fastCoef);
        modDepthSm.initialise(initial.modDepth, fastCoef);
        modRateSm.initialise(initial.modRateHz, fastCoef);
        drySm.initialise(initial.dry, fastCoef);
        wetSm.initialise(initial.wet, fastCoef);

        cardIndex = clampCardIndex(initial.cardIndex);
        const double morphCoef = coefficientForTau(0.400, sampleRate);
        const auto& def = kCards[static_cast<size_t>(cardIndex)];
        cardEarlySm.initialise(def.earlyScale, morphCoef);
        cardWashSm.initialise(def.washAdd, morphCoef);
        cardDampHighSm.initialise(def.dampHighAdd, morphCoef);
        cardDampMidSm.initialise(def.dampMidAdd, morphCoef);
        cardDampLowSm.initialise(def.dampLowAdd, morphCoef);
        cardModSm.initialise(def.modMul, morphCoef);
        cardHarmSm.initialise(def.harmAdd, morphCoef);

        for (int i = 0; i < kNumLines; ++i)
        {
            ratioSm[static_cast<size_t>(i)].initialise(cardLineRatio(cardIndex, i), morphCoef);
            signSm[static_cast<size_t>(i)].initialise(cardFlipSign(cardIndex, i), morphCoef);
            gainSm[static_cast<size_t>(i)].initialise(0.0, coefficientForTau(0.015, sampleRate));
        }

        dcX.fill(0.0);
        dcY.fill(0.0);
        lowX.fill(0.0);
        lowY.fill(0.0);
        midX1.fill(0.0);
        midX2.fill(0.0);
        midY1.fill(0.0);
        midY2.fill(0.0);
        highState.fill(0.0);
        edgeStateL = 0.0;
        edgeStateR = 0.0;
        for (int i = 0; i < kNumLines; ++i)
        {
            const double a = static_cast<double>(i);
            modPhase1[static_cast<size_t>(i)] = std::fmod(a * 2.39996322972865332, kTwoPi);
            modPhase2[static_cast<size_t>(i)] = std::fmod(a * 1.32471795724474603, kTwoPi);
        }

        currentControls = initial;
        updateGainTargets(initial);
        updateBlockCoefficients();
        prepared = true;
    }

    void release()
    {
        prepared = false;
        preRingL.clear();
        preRingR.clear();
        earlyRingL.clear();
        earlyRingR.clear();
        for (auto& line : fdnRings)
            line.clear();
        for (auto& ch : diffusers)
            for (auto& stage : ch)
            {
                stage.inRing.clear();
                stage.outRing.clear();
            }
    }

    bool isPrepared() const noexcept { return prepared; }

    void setTargets(const Controls& controls)
    {
        currentControls = controls;
        predelaySm.setTarget(controls.predelayMs);
        earlyLevelSm.setTarget(controls.earlyLevel);
        edgeSm.setTarget(controls.edge);
        washSm.setTarget(controls.wash);
        decayRtSm.setTarget(controls.decaySec);
        sizeSm.setTarget(controls.sizePct);
        dampHighSm.setTarget(controls.dampHigh);
        dampMidSm.setTarget(controls.dampMid);
        dampLowSm.setTarget(controls.dampLow);
        harmonicsSm.setTarget(controls.harmonics);
        modDepthSm.setTarget(controls.modDepth);
        modRateSm.setTarget(controls.modRateHz);
        drySm.setTarget(controls.dry);
        wetSm.setTarget(controls.wet);

        const int newCard = clampCardIndex(controls.cardIndex);
        if (newCard != cardIndex)
        {
            cardIndex = newCard;
            const auto& def = kCards[static_cast<size_t>(cardIndex)];
            cardEarlySm.setTarget(def.earlyScale);
            cardWashSm.setTarget(def.washAdd);
            cardDampHighSm.setTarget(def.dampHighAdd);
            cardDampMidSm.setTarget(def.dampMidAdd);
            cardDampLowSm.setTarget(def.dampLowAdd);
            cardModSm.setTarget(def.modMul);
            cardHarmSm.setTarget(def.harmAdd);
            for (int i = 0; i < kNumLines; ++i)
            {
                ratioSm[static_cast<size_t>(i)].setTarget(cardLineRatio(cardIndex, i));
                signSm[static_cast<size_t>(i)].setTarget(cardFlipSign(cardIndex, i));
            }
        }

        updateGainTargets(controls);
        updateBlockCoefficients();
    }

    void process(const SampleType* in0, const SampleType* in1,
                 SampleType* out0, SampleType* out1,
                 int numSamples, bool stereo)
    {
        if (! prepared)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                out0[i] = static_cast<SampleType>(sanitiseInput(static_cast<double>(in0[i])));
                if (stereo && out1 != nullptr && in1 != nullptr)
                    out1[i] = static_cast<SampleType>(sanitiseInput(static_cast<double>(in1[i])));
            }
            return;
        }

        for (int n = 0; n < numSamples; ++n)
        {
            const double inL = sanitiseInput(static_cast<double>(in0[n]));
            const double inR = stereo ? sanitiseInput(static_cast<double>(in1[n])) : inL;

            const double predelayMs = predelaySm.next();
            const double earlyLevel = earlyLevelSm.next();
            edgeSm.next();
            washSm.next();
            decayRtSm.next();
            const double sizeScale = sizeSm.next() / 100.0;
            dampHighSm.next();
            dampMidSm.next();
            dampLowSm.next();
            const double harmonicsAmt = harmonicsSm.next();
            const double modDepthAmt = modDepthSm.next();
            const double modRate = modRateSm.next();
            const double dryGain = drySm.next();
            const double wetGain = wetSm.next();
            const double cardEarlyScale = cardEarlySm.next();
            const double cardWashAdd = cardWashSm.next();
            cardDampHighSm.next();
            cardDampMidSm.next();
            cardDampLowSm.next();
            const double cardModMul = cardModSm.next();
            const double cardHarmAdd = cardHarmSm.next();

            // Pre-delay: write then read, so 0 ms is the current sample.
            preRingL[static_cast<size_t>(preWrite)] = static_cast<SampleType>(inL);
            preRingR[static_cast<size_t>(preWrite)] = static_cast<SampleType>(inR);
            const int preLast = preWrite;
            preWrite = preWrite + 1 >= preCap ? 0 : preWrite + 1;
            const double preDelaySamples = predelayMs * sampleRate / 1000.0;
            const double wetInL = readCubic(preRingL, preLast, preDelaySamples);
            const double wetInR = stereo ? readCubic(preRingR, preLast, preDelaySamples) : wetInL;

            // Early reflections: 24-tap lattice into the wet-input ring.
            earlyRingL[static_cast<size_t>(earlyWrite)] = static_cast<SampleType>(wetInL);
            earlyRingR[static_cast<size_t>(earlyWrite)] = static_cast<SampleType>(wetInR);
            const int earlyLast = earlyWrite;
            earlyWrite = earlyWrite + 1 >= earlyCap ? 0 : earlyWrite + 1;
            double earlySumL = 0.0;
            double earlySumR = 0.0;
            const double earlyScale = sizeScale * juce::jlimit(0.2, 2.0, cardEarlyScale);
            for (const auto& tap : earlyTaps)
            {
                earlySumL += tap.ampL * readCubic(earlyRingL, earlyLast, tap.msL * earlyScale * sampleRate / 1000.0);
                earlySumR += tap.ampR * readCubic(earlyRingR, earlyLast, tap.msR * earlyScale * sampleRate / 1000.0);
            }
            edgeStateL = clampSafe(edgeStateL + edgeCoeff * (earlySumL * earlyLevel - edgeStateL));
            edgeStateR = clampSafe(edgeStateR + edgeCoeff * (earlySumR * earlyLevel - edgeStateR));
            const double earlyOutL = edgeStateL;
            const double earlyOutR = stereo ? edgeStateR : edgeStateL;

            // Input diffusion (stereo Schroeder chains, Wash convex blend).
            const double diffusedL = diffuseWet(0, wetInL);
            const double diffusedR = stereo ? diffuseWet(1, wetInR) : diffusedL;
            const double washEff = clamp01(washSm.value + cardWashAdd);
            const double tankL = (1.0 - washEff) * wetInL + washEff * diffusedL;
            const double tankR = stereo ? (1.0 - washEff) * wetInR + washEff * diffusedR : tankL;
            const double sumIn = 0.5 * (tankL + tankR);
            const double diffIn = 0.5 * (tankL - tankR);

            // FDN lines: canonical loop order (DSP_RULES §1).
            const double harmEff = clamp01(harmonicsAmt + cardHarmAdd);
            const double drive = 1.0 + 3.0 * harmEff;
            const double modDepthEff = juce::jlimit(0.0, 2.0, modDepthAmt * cardModMul);
            std::array<double, kNumLines> damped {};
            std::array<double, kNumLines> feedback {};

            for (int i = 0; i < kNumLines; ++i)
            {
                const size_t li = static_cast<size_t>(i);
                const double inc = kTwoPi * modRate * kModRatios[li] / sampleRate;
                modPhase1[li] += inc;
                if (modPhase1[li] >= kTwoPi)
                    modPhase1[li] -= kTwoPi;
                modPhase2[li] += inc * 1.6180339887498949;
                if (modPhase2[li] >= kTwoPi)
                    modPhase2[li] -= kTwoPi;
                const double modVal = modDepthEff * 0.012
                    * (std::sin(modPhase1[li]) + 0.5 * std::sin(modPhase2[li])) / 1.5;

                const double nominal = kBaseLengths[li] * (sampleRate / 44100.0)
                    * sizeScale * ratioSm[li].next();
                const double effectiveLength = nominal * (1.0 + modVal);
                const double read = readCubic(fdnRings[li], fdnWrites[li], effectiveLength);

                // 1) DC blocker (15 Hz) on the circulating signal only.
                const double dcOut = read - dcX[li] + dcCoeff * dcY[li];
                dcX[li] = clampSafe(read);
                dcY[li] = clampSafe(dcOut);

                // 2) Low trim (one-pole HP) — Damp Low.
                const double lowOut = dcOut - lowX[li] + lowCoeff * lowY[li];
                lowX[li] = clampSafe(dcOut);
                lowY[li] = clampSafe(lowOut);

                // 3) Mid body cut (RBJ peaking, cut only) — Damp Mid.
                double midOut = lowOut;
                if (midBypass)
                {
                    const double tracked = clampSafe(lowOut);
                    midX2[li] = midX1[li];
                    midX1[li] = tracked;
                    midY2[li] = midY1[li];
                    midY1[li] = tracked;
                    midOut = tracked;
                }
                else
                {
                    const double y = midB0 * lowOut + midB1 * midX1[li] + midB2 * midX2[li]
                        - midA1 * midY1[li] - midA2 * midY2[li];
                    midOut = clampSafe(y);
                    midX2[li] = midX1[li];
                    midX1[li] = clampSafe(lowOut);
                    midY2[li] = midY1[li];
                    midY1[li] = midOut;
                }

                // 4) High damping (one-pole LP) — Damp High.
                const double hs = clampSafe(highState[li] + highCoeff * (midOut - highState[li]));
                highState[li] = hs;
                damped[li] = hs;

                // 5) Soft-clip the feedback product (ceiling 0.5), §2 rule.
                const double product = hs * gainSm[li].next();
                feedback[li] = 0.5 * std::tanh(2.0 * drive * product) / drive;
            }

            // Hadamard scattering (orthogonal, scaled 1/4) + injection + write.
            for (int i = 0; i < kNumLines; ++i)
            {
                double mixed = 0.0;
                for (int j = 0; j < kNumLines; ++j)
                    mixed += hadamardSign(i, j) * feedback[static_cast<size_t>(j)];
                mixed *= 0.25;

                const size_t li = static_cast<size_t>(i);
                const double inj = 0.25 * (injSign(i) * signSm[li].next() * sumIn
                    + 0.5 * diffSign(i) * diffIn);
                const double writeValue = clampSafe(mixed + inj);
                fdnRings[li][static_cast<size_t>(fdnWrites[li])] = static_cast<SampleType>(writeValue);
                fdnWrites[li] = fdnWrites[li] + 1 >= fdnCapacity() ? 0 : fdnWrites[li] + 1;
            }

            double wetFdnL = 0.0;
            double wetFdnR = 0.0;
            for (int i = 0; i < kNumLines; ++i)
            {
                wetFdnL += outSignL(i) * damped[static_cast<size_t>(i)];
                wetFdnR += outSignR(i) * damped[static_cast<size_t>(i)];
            }
            wetFdnL *= 0.25;
            wetFdnR *= 0.25;

            double wetSignalL = wetFdnL + earlyOutL;
            double wetSignalR = wetFdnR + earlyOutR;
            if (! stereo)
            {
                const double avg = 0.5 * (wetSignalL + wetSignalR);
                wetSignalL = avg;
                wetSignalR = avg;
            }

            out0[n] = static_cast<SampleType>(clampSafe(dryGain * inL + wetGain * wetSignalL));
            if (stereo && out1 != nullptr)
                out1[n] = static_cast<SampleType>(clampSafe(dryGain * inR + wetGain * wetSignalR));
        }
    }

private:
    static constexpr int kNumLines = 16;
    static constexpr int kNumDiffusers = 4;
    static constexpr int kNumEarlyPairs = 12;
    static constexpr double kDiffuserGain = 0.72;
    static constexpr double kRateRef = 44100.0;

    // Mutually prime FDN lengths at 44.1 kHz (verified pairwise coprime).
    static constexpr std::array<double, kNumLines> kBaseLengths {{
        1259.0, 1373.0, 1493.0, 1613.0, 1733.0, 1861.0, 1973.0, 2099.0,
        2213.0, 2333.0, 2459.0, 2579.0, 2693.0, 2819.0, 2939.0, 3061.0
    }};
    static constexpr std::array<double, kNumLines> kModRatios {{
        1.00, 1.07, 0.93, 1.19, 0.87, 1.13, 0.97, 1.23,
        0.83, 1.11, 0.91, 1.17, 0.89, 1.03, 0.95, 1.21
    }};
    static constexpr std::array<std::array<double, kNumDiffusers>, 2> kDiffuserDelays {{
        std::array<double, kNumDiffusers> {{ 149.0, 223.0, 379.0, 563.0 }},
        std::array<double, kNumDiffusers> {{ 167.0, 241.0, 401.0, 557.0 }}
    }};

    struct EarlyTap
    {
        double msL = 0.0;
        double msR = 0.0;
        double ampL = 0.0;
        double ampR = 0.0;
    };

    struct DiffuserStage
    {
        std::vector<SampleType> inRing;
        std::vector<SampleType> outRing;
        int write = 0;
        double delaySamples = 0.0;
    };

    static int wrapIndex(int index, int cap) noexcept
    {
        int r = index % cap;
        return r < 0 ? r + cap : r;
    }

    // 4-point Lagrange cubic read at (referenceIndex - delay), clamped to
    // the min/max of its four taps so interpolation can never boost (§5).
    static double readCubic(const std::vector<SampleType>& ring, int referenceIndex, double delay) noexcept
    {
        const int cap = static_cast<int>(ring.size());
        if (cap <= 0)
            return 0.0;
        const double pos = static_cast<double>(referenceIndex) - delay;
        const double base = std::floor(pos);
        const int i0 = static_cast<int>(base);
        const double frac = pos - base;
        const double s0 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(i0 - 1, cap))]);
        const double s1 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(i0, cap))]);
        const double s2 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(i0 + 1, cap))]);
        const double s3 = static_cast<double>(ring[static_cast<size_t>(wrapIndex(i0 + 2, cap))]);
        const double x = frac;
        const double w0 = -x * (x - 1.0) * (x - 2.0) / 6.0;
        const double w1 = (x + 1.0) * (x - 1.0) * (x - 2.0) / 2.0;
        const double w2 = -(x + 1.0) * x * (x - 2.0) / 2.0;
        const double w3 = (x + 1.0) * x * (x - 1.0) / 6.0;
        const double value = w0 * s0 + w1 * s1 + w2 * s2 + w3 * s3;
        const double lo = std::min(std::min(s0, s1), std::min(s2, s3));
        const double hi = std::max(std::max(s0, s1), std::max(s2, s3));
        return clampSafe(juce::jlimit(lo, hi, value));
    }

    // Sylvester Hadamard signs: H[i][j] = (-1)^popcount(i & j).
    static double hadamardSign(int i, int j) noexcept
    {
        unsigned x = static_cast<unsigned>(i & j);
        int bits = 0;
        while (x != 0u)
        {
            bits += static_cast<int>(x & 1u);
            x >>= 1u;
        }
        return (bits % 2) == 0 ? 1.0 : -1.0;
    }

    static double injSign(int i) noexcept { return (i % 2) == 0 ? 1.0 : -1.0; }
    static double diffSign(int i) noexcept { return ((i >> 1) & 1) == 0 ? 1.0 : -1.0; }
    static double outSignL(int i) noexcept { return (i & 1) == 0 ? 1.0 : -1.0; }
    static double outSignR(int i) noexcept { return ((i >> 1) & 1) == 0 ? -1.0 : 1.0; }

    int fdnCapacity() const noexcept
    {
        // Longest line at Size 200 %, card ratio 1.21, modulation + margin.
        const double scale = (sampleRate / kRateRef) * 2.0 * 1.21 * 1.05;
        return static_cast<int>(std::ceil(kBaseLengths.back() * scale)) + 64;
    }

    void buildEarlyTaps()
    {
        static constexpr std::array<double, kNumEarlyPairs> kTimesMs {{
            2.9, 5.3, 8.1, 11.7, 15.9, 21.3, 27.9, 35.7, 44.7, 55.1, 66.9, 79.9
        }};
        static constexpr std::array<double, kNumEarlyPairs> kSignL {{
            1, -1, 1, -1, 1, -1, -1, 1, -1, 1, -1, 1
        }};
        static constexpr std::array<double, kNumEarlyPairs> kSignR {{
            -1, 1, 1, -1, -1, 1, 1, -1, 1, -1, 1, -1
        }};
        double sumAbsL = 0.0;
        double sumAbsR = 0.0;
        for (int k = 0; k < kNumEarlyPairs; ++k)
        {
            const size_t ki = static_cast<size_t>(k);
            auto& tap = earlyTaps[ki];
            const double amp = 0.62 * std::pow(0.84, static_cast<double>(k));
            tap.msL = kTimesMs[ki];
            tap.msR = kTimesMs[ki] * 1.03 + (k % 2 != 0 ? 0.21 : -0.13);
            tap.ampL = kSignL[ki] * amp;
            tap.ampR = kSignR[ki] * amp * 0.94;
            sumAbsL += std::abs(tap.ampL);
            sumAbsR += std::abs(tap.ampR);
        }
        const double scaleL = sumAbsL > 0.0 ? 0.85 / sumAbsL : 0.0;
        const double scaleR = sumAbsR > 0.0 ? 0.85 / sumAbsR : 0.0;
        for (auto& tap : earlyTaps)
        {
            tap.ampL *= scaleL;
            tap.ampR *= scaleR;
        }
    }

    double diffuseWet(int channel, double x)
    {
        double v = x;
        for (int stage = 0; stage < kNumDiffusers; ++stage)
        {
            auto& diffuser = diffusers[static_cast<size_t>(channel)][static_cast<size_t>(stage)];
            const double xDelayed = readCubic(diffuser.inRing, diffuser.write, diffuser.delaySamples);
            const double yDelayed = readCubic(diffuser.outRing, diffuser.write, diffuser.delaySamples);
            const double y = clampSafe(-kDiffuserGain * v + xDelayed + kDiffuserGain * yDelayed);
            diffuser.inRing[static_cast<size_t>(diffuser.write)] = static_cast<SampleType>(v);
            diffuser.outRing[static_cast<size_t>(diffuser.write)] = static_cast<SampleType>(y);
            const int cap = static_cast<int>(diffuser.inRing.size());
            diffuser.write = diffuser.write + 1 >= cap ? 0 : diffuser.write + 1;
            v = y;
        }
        return v;
    }

    void updateGainTargets(const Controls& controls)
    {
        const double rt = juce::jlimit(0.05, 50.0, controls.decaySec);
        const double sizeScale = juce::jlimit(0.5, 2.0, controls.sizePct / 100.0);
        for (int i = 0; i < kNumLines; ++i)
        {
            const size_t li = static_cast<size_t>(i);
            const double dSec = kBaseLengths[li] * sizeScale
                * ratioSm[li].target / kRateRef;
            const double g = std::pow(10.0, -3.0 * dSec / rt);
            gainSm[li].setTarget(juce::jlimit(0.0, 0.999, g));
        }
    }

    void updateBlockCoefficients()
    {
        const double effLow = clamp01(dampLowSm.value + cardDampLowSm.value);
        const double fcLow = 15.0 * std::pow(300.0 / 15.0, effLow);
        lowCoeff = std::exp(-kTwoPi * fcLow / sampleRate);

        const double effMid = clamp01(dampMidSm.value + cardDampMidSm.value);
        midBypass = effMid <= 0.0001;
        if (! midBypass)
        {
            const double gainDb = -12.0 * effMid;
            const double a = std::pow(10.0, gainDb / 40.0);
            const double w = kTwoPi * 400.0 / sampleRate;
            const double alpha = std::sin(w) / (2.0 * 0.9);
            const double cosw = std::cos(w);
            const double b0 = 1.0 + alpha * a;
            const double b1 = -2.0 * cosw;
            const double b2 = 1.0 - alpha * a;
            const double a0 = 1.0 + alpha / a;
            const double a1 = -2.0 * cosw;
            const double a2 = 1.0 - alpha / a;
            midB0 = b0 / a0;
            midB1 = b1 / a0;
            midB2 = b2 / a0;
            midA1 = a1 / a0;
            midA2 = a2 / a0;
        }

        const double effHigh = clamp01(dampHighSm.value + cardDampHighSm.value);
        const double fcHighMax = 0.45 * sampleRate;
        const double fcHigh = fcHighMax * std::pow(2500.0 / fcHighMax, effHigh);
        highCoeff = 1.0 - std::exp(-kTwoPi * fcHigh / sampleRate);

        const double fcEdgeMax = std::min(0.45 * sampleRate, 18000.0);
        const double fcEdge = fcEdgeMax * std::pow(800.0 / fcEdgeMax, clamp01(edgeSm.value));
        edgeCoeff = 1.0 - std::exp(-kTwoPi * fcEdge / sampleRate);
    }

    double sampleRate = 44100.0;
    bool prepared = false;
    Controls currentControls {};
    int cardIndex = 0;

    std::vector<SampleType> preRingL, preRingR;
    int preCap = 0;
    int preWrite = 0;

    std::vector<SampleType> earlyRingL, earlyRingR;
    int earlyCap = 0;
    int earlyWrite = 0;
    std::array<EarlyTap, kNumEarlyPairs> earlyTaps {};

    std::array<std::vector<SampleType>, kNumLines> fdnRings;
    std::array<int, kNumLines> fdnWrites {};

    std::array<std::array<DiffuserStage, kNumDiffusers>, 2> diffusers;

    std::array<double, kNumLines> dcX {}, dcY {}, lowX {}, lowY {};
    std::array<double, kNumLines> midX1 {}, midX2 {}, midY1 {}, midY2 {};
    std::array<double, kNumLines> highState {};
    std::array<double, kNumLines> modPhase1 {}, modPhase2 {};
    double edgeStateL = 0.0;
    double edgeStateR = 0.0;

    double dcCoeff = 0.0;
    double lowCoeff = 0.0;
    double highCoeff = 0.0;
    double edgeCoeff = 0.0;
    double midB0 = 1.0, midB1 = 0.0, midB2 = 0.0, midA1 = 0.0, midA2 = 0.0;
    bool midBypass = true;

    OnePole predelaySm, earlyLevelSm, edgeSm, washSm, decayRtSm, sizeSm;
    OnePole dampHighSm, dampMidSm, dampLowSm, harmonicsSm, modDepthSm, modRateSm;
    OnePole drySm, wetSm;
    OnePole cardEarlySm, cardWashSm, cardDampHighSm, cardDampMidSm, cardDampLowSm;
    OnePole cardModSm, cardHarmSm;
    std::array<OnePole, kNumLines> ratioSm {}, signSm {}, gainSm {};
};

namespace
{
juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        })
        .withLabel("%");
}

juce::AudioParameterFloatAttributes edgeAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v <= 0.001f)
                return juce::String("Edge");
            if (v >= 0.999f)
                return juce::String("Soft");
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.equalsIgnoreCase("Edge"))
                return 0.0f;
            if (trimmed.equalsIgnoreCase("Soft"))
                return 1.0f;
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        })
        .withLabel("%");
}

juce::AudioParameterFloatAttributes millisecondAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 1) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        })
        .withLabel("ms");
}

juce::AudioParameterFloatAttributes secondAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v < 1.0f)
                return juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
            return juce::String(v, 1) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            const float num = trimmed.getFloatValue();
            if (trimmed.endsWithIgnoreCase("ms"))
                return num / 1000.0f;
            return num;
        })
        .withLabel("s");
}

juce::AudioParameterFloatAttributes hertzAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        })
        .withLabel("Hz");
}

juce::AudioParameterFloatAttributes sizePercentAttributes()
{
    return juce::AudioParameterFloatAttributes()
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
        })
        .withLabel("%");
}

std::unique_ptr<juce::AudioParameterFloat> makePercentParam(const char* id, const char* name,
                                                           float def, juce::AudioParameterFloat*& outParam)
{
    auto param = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name, juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f),
        def, percentAttributes());
    outParam = param.get();
    return param;
}

} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    engineFloat = std::make_unique<YoinEngine<float>>();
    engineDouble = std::make_unique<YoinEngine<double>>();

    // I. The Registration Notch.
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "registration", "Registration Notch", "|");

        auto predelayRange = juce::NormalisableRange<float>(0.0f, 200.0f, 0.1f);
        predelayRange.setSkewForCentre(40.0f);
        auto predelay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("predelay", 1), "Pre-Delay", predelayRange, 12.0f, millisecondAttributes());
        predelayParam = predelay.get();
        group->addChild(std::move(predelay));

        group->addChild(makePercentParam("earlylevel", "Early Level", 0.35f, earlyLevelParam));
        {
            auto edge = std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID("edge", 1), "Edge",
                juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.5f, edgeAttributes());
            edgeParam = edge.get();
            group->addChild(std::move(edge));
        }
        addParameterGroup(std::move(group));
    }

    // II. Bokashi in Code.
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "bokashi", "Bokashi FDN", "|");

        group->addChild(makePercentParam("wash", "Wash", 0.65f, washParam));

        auto decayRange = juce::NormalisableRange<float>(0.3f, 10.0f, 0.01f);
        decayRange.setSkewForCentre(2.0f);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", decayRange, 2.8f, secondAttributes());
        decayParam = decay.get();
        group->addChild(std::move(decay));

        auto size = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("size", 1), "Size",
            juce::NormalisableRange<float>(50.0f, 200.0f, 0.5f), 100.0f, sizePercentAttributes());
        sizeParam = size.get();
        group->addChild(std::move(size));
        addParameterGroup(std::move(group));
    }

    // III. Absorbency of Paper.
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "absorbency", "Absorbency", "|");

        group->addChild(makePercentParam("damphigh", "Damp High", 0.45f, dampHighParam));
        group->addChild(makePercentParam("dampmid", "Damp Mid", 0.20f, dampMidParam));
        group->addChild(makePercentParam("damplow", "Damp Low", 0.15f, dampLowParam));
        group->addChild(makePercentParam("harmonics", "Harmonics", 0.15f, harmonicsParam));
        group->addChild(makePercentParam("moddepth", "Mod Depth", 0.25f, modDepthParam));

        auto modRateRange = juce::NormalisableRange<float>(0.05f, 5.0f, 0.01f);
        modRateRange.setSkewForCentre(0.5f);
        auto modRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("modrate", 1), "Mod Rate", modRateRange, 0.35f, hertzAttributes());
        modRateParam = modRate.get();
        group->addChild(std::move(modRate));

        group->addChild(makePercentParam("dry", "Dry", 1.0f, dryParam));
        group->addChild(makePercentParam("wet", "Wet", 0.80f, wetParam));
        addParameterGroup(std::move(group));
    }

    // IV. The Twelve Cards.
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "cards", "Twelve Cards", "|");
        auto card = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("card", 1), "Card",
            juce::StringArray { "01 Matsu", "02 Ume", "03 Sakura", "04 Fuji", "05 Ayame",
                                "06 Botan", "07 Hagi", "08 Susuki", "09 Kiku", "10 Momiji",
                                "11 Yanagi", "12 Kiri" },
            0);
        cardParam = card.get();
        group->addChild(std::move(card));
        addParameterGroup(std::move(group));
    }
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
    return 10.2;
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

namespace
{
Controls readControls(juce::AudioParameterFloat* predelay,
                      juce::AudioParameterFloat* earlyLevel,
                      juce::AudioParameterFloat* edge,
                      juce::AudioParameterFloat* wash,
                      juce::AudioParameterFloat* decay,
                      juce::AudioParameterFloat* size,
                      juce::AudioParameterFloat* dampHigh,
                      juce::AudioParameterFloat* dampMid,
                      juce::AudioParameterFloat* dampLow,
                      juce::AudioParameterFloat* harmonics,
                      juce::AudioParameterFloat* modDepth,
                      juce::AudioParameterFloat* modRate,
                      juce::AudioParameterFloat* dry,
                      juce::AudioParameterFloat* wet,
                      juce::AudioParameterChoice* card)
{
    Controls controls;
    // Range-checked load: a hostile/corrupt denormalised value (including
    // NaN, whose comparisons all fail) falls back to the design default
    // instead of poisoning a smoother for the life of the engine.
    const auto load = [](juce::AudioParameterFloat* param, double fallback, double lo, double hi)
    {
        if (param == nullptr)
            return fallback;
        const double v = static_cast<double>(param->get());
        return (v >= lo && v <= hi) ? v : fallback;
    };
    controls.predelayMs = load(predelay, controls.predelayMs, 0.0, 200.0);
    controls.earlyLevel = load(earlyLevel, controls.earlyLevel, 0.0, 1.0);
    controls.edge = load(edge, controls.edge, 0.0, 1.0);
    controls.wash = load(wash, controls.wash, 0.0, 1.0);
    controls.decaySec = load(decay, controls.decaySec, 0.3, 10.0);
    controls.sizePct = load(size, controls.sizePct, 50.0, 200.0);
    controls.dampHigh = load(dampHigh, controls.dampHigh, 0.0, 1.0);
    controls.dampMid = load(dampMid, controls.dampMid, 0.0, 1.0);
    controls.dampLow = load(dampLow, controls.dampLow, 0.0, 1.0);
    controls.harmonics = load(harmonics, controls.harmonics, 0.0, 1.0);
    controls.modDepth = load(modDepth, controls.modDepth, 0.0, 1.0);
    controls.modRateHz = load(modRate, controls.modRateHz, 0.05, 5.0);
    controls.dry = load(dry, controls.dry, 0.0, 1.0);
    controls.wet = load(wet, controls.wet, 0.0, 1.0);
    controls.cardIndex = card != nullptr ? clampCardIndex(card->getIndex()) : 0;
    return controls;
}
} // namespace

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const Controls controls = readControls(predelayParam, earlyLevelParam, edgeParam, washParam,
                                                  decayParam, sizeParam, dampHighParam, dampMidParam,
                                                  dampLowParam, harmonicsParam, modDepthParam, modRateParam,
                                                  dryParam, wetParam, cardParam);
    engineFloat->prepare(sampleRate, controls);
    engineDouble->prepare(sampleRate, controls);
    enginesPrepared = true;
    setLatencySamples(0);
}

void PluginProcessor::releaseResources()
{
    engineFloat->release();
    engineDouble->release();
    enginesPrepared = false;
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

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (! (getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0 || numSamples <= 0)
        return;

    const bool stereo = numChannels > 1;
    const SampleType* in0 = mainInput.getReadPointer(0);
    const SampleType* in1 = stereo ? mainInput.getReadPointer(1) : nullptr;
    SampleType* out0 = mainOutput.getWritePointer(0);
    SampleType* out1 = stereo ? mainOutput.getWritePointer(1) : nullptr;

    if (! enginesPrepared)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            out0[i] = static_cast<SampleType>(sanitiseInput(static_cast<double>(in0[i])));
            if (stereo && out1 != nullptr && in1 != nullptr)
                out1[i] = static_cast<SampleType>(sanitiseInput(static_cast<double>(in1[i])));
        }
        return;
    }

    const Controls controls = readControls(predelayParam, earlyLevelParam, edgeParam, washParam,
                                                  decayParam, sizeParam, dampHighParam, dampMidParam,
                                                  dampLowParam, harmonicsParam, modDepthParam, modRateParam,
                                                  dryParam, wetParam, cardParam);

    if constexpr (std::is_same_v<SampleType, float>)
    {
        engineFloat->setTargets(controls);
        engineFloat->process(in0, in1, out0, out1, numSamples, stereo);
    }
    else
    {
        engineDouble->setTargets(controls);
        engineDouble->process(in0, in1, out0, out1, numSamples, stereo);
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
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
                        param->setValueNotifyingHost(static_cast<float>(std::clamp(val, 0.0, 1.0)));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
