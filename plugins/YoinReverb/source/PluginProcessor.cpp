#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace
{
constexpr double kPi = 3.14159265358979323846;

// Range-check sanitisation (AGENTS.md §7): comparisons only, never
// isnan/isinf, so behaviour is identical under /fp:fast. NaN patterns
// fail every comparison and fall through to 0.
inline double sanitizeInput(double v) noexcept
{
    if (v >= -4.0 && v <= 4.0)
        return v;
    if (v > 4.0)
        return 4.0;
    if (v < -4.0)
        return -4.0;
    return 0.0;
}

inline double boundedState(double v, double ceiling = 2.0) noexcept
{
    if (v >= -ceiling && v <= ceiling)
        return v;
    if (v > ceiling)
        return ceiling;
    if (v < -ceiling)
        return -ceiling;
    return 0.0;
}

// Final per-sample guard: hard clamp to [-2, 2], no saturation (DESIGN §3.4).
inline double safetyClamp(double v) noexcept
{
    if (v >= -2.0 && v <= 2.0)
        return v;
    if (v > 2.0)
        return 2.0;
    if (v < -2.0)
        return -2.0;
    return 0.0;
}

inline double clamp01(double v) noexcept
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

// Per-sample one-pole smoother with double state, advanced once per
// sample (shared across channels). Snapped at prepare so a constant
// parameter renders identically at every block size.
struct OnePole
{
    double state = 0.0;
    double target = 0.0;
    double coef = 1.0;

    void init(double tauSeconds, double sampleRate) noexcept
    {
        coef = (tauSeconds <= 0.0 || sampleRate <= 0.0)
                   ? 1.0
                   : 1.0 - std::exp(-1.0 / (tauSeconds * sampleRate));
    }
    void snap(double v) noexcept { state = target = v; }
    void setTarget(double v) noexcept { target = v; }
    double next() noexcept
    {
        state += coef * (target - state);
        if (! (state >= -1.0e9 && state <= 1.0e9))
            state = target;
        return state;
    }
    double value() const noexcept { return state; }
};

inline std::uint32_t hash32(int a, int b) noexcept
{
    std::uint32_t x = 0x9e3779b9u * static_cast<std::uint32_t>(a + 1)
                    + 0x85ebca6bu * static_cast<std::uint32_t>(b + 1);
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    x ^= x >> 16;
    return x;
}

inline double hash01(int a, int b) noexcept
{
    return static_cast<double>(hash32(a, b) >> 8) / 16777216.0;
}

struct CardDef
{
    double lenScale;
    double earlyTimeScale;
    double dampHighAdd;
    double dampMidAdd;
    double dampLowAdd;
    double washAdd;
    double modMul;
    double harmAdd;
    double decayMul;
    double lineDev;
};

// Twelve Cards macro-topology table (DESIGN.md §3.5).
constexpr std::array<CardDef, 12> kCards {{
    { 1.00, 0.90, -0.25, -0.10, -0.05, -0.10, 0.6, -0.05, 0.80, 0.00 }, // Jan Matsu
    { 1.00, 0.92, -0.15, -0.05,  0.00, -0.05, 0.7,  0.00, 0.85, 0.01 }, // Feb Ume
    { 1.03, 0.95, -0.10,  0.00,  0.05,  0.00, 0.8,  0.05, 0.90, 0.02 }, // Mar Sakura
    { 1.06, 0.98, -0.05,  0.05,  0.05,  0.05, 0.9,  0.05, 0.95, 0.02 }, // Apr Fuji
    { 1.08, 1.00,  0.00,  0.05,  0.10,  0.05, 1.0,  0.05, 1.00, 0.03 }, // May Ayame
    { 1.10, 1.02,  0.00,  0.10,  0.10,  0.10, 1.1,  0.10, 1.05, 0.03 }, // Jun Botan
    { 1.12, 1.05,  0.05,  0.10,  0.15,  0.10, 1.2,  0.10, 1.10, 0.04 }, // Jul Hagio
    { 1.15, 1.08, -0.35, -0.05,  0.10,  0.15, 1.3,  0.20, 1.40, 0.04 }, // Aug Susuki
    { 1.12, 1.05, -0.10,  0.05,  0.05,  0.10, 1.2,  0.10, 1.15, 0.04 }, // Sep Kiku
    { 1.05, 0.92, -0.05,  0.10,  0.15,  0.05, 1.0,  0.05, 1.00, 0.03 }, // Oct Momiji
    { 1.18, 1.15,  0.30,  0.20,  0.20,  0.25, 2.0,  0.10, 1.25, 0.06 }, // Nov Yanagi
    { 1.10, 0.98, -0.15,  0.00,  0.10,  0.00, 0.9,  0.15, 1.20, 0.03 }, // Dec Kiri
}};

inline int clampCardIndex(int index) noexcept
{
    return index < 0 ? 0 : (index > 11 ? 11 : index);
}

inline double cardSign(int card, int line) noexcept
{
    if (card <= 0)
        return 1.0; // January is the identity reference topology
    return ((hash32(card, line + 32) >> 7) & 1u) != 0u ? -1.0 : 1.0;
}

// Hadamard sign for Sylvester row r, column i.
inline double hadamardSign(int row, int col) noexcept
{
    int bits = row & col;
    int parity = 0;
    while (bits != 0)
    {
        parity ^= (bits & 1);
        bits >>= 1;
    }
    return parity != 0 ? -1.0 : 1.0;
}

struct EngineControls
{
    double predelayMs = 12.0;
    double earlyLevelDb = -12.0;
    double earlySoft = 0.30;   // 0..1
    double wash = 0.65;        // 0..1
    double decayS = 2.8;
    double sizeScale = 1.0;    // 0.5..2
    double dampHigh = 0.45;    // 0..1
    double dampMid = 0.20;
    double dampLow = 0.15;
    double harmonics = 0.15;   // 0..1
    double modDepth = 0.25;    // 0..1
    double modRateHz = 0.35;
    double dry = 1.0;          // 0..1
    double wet = 0.80;         // 0..1
    double cardMorph = 0.0;    // 0..1
    int cardA = 0;
    int cardB = 10;
};

double loadRaw(const juce::AudioParameterFloat* param, double fallback,
               double lo, double hi) noexcept
{
    if (param == nullptr)
        return fallback;
    const double v = static_cast<double>(param->get());
    if (! (v >= lo && v <= hi))
        return v > hi ? hi : (v < lo ? lo : fallback);
    return v;
}

int loadChoice(const juce::AudioParameterChoice* param, int fallback, int lo, int hi) noexcept
{
    if (param == nullptr)
        return fallback;
    const int v = param->getIndex();
    return v < lo ? lo : (v > hi ? hi : v);
}

} // namespace

// ---------- templated engine (float and double paths) ----------

template <typename SampleType>
class YoinEngine
{
public:
    void prepare(double sampleRate, const EngineControls& initial,
                 std::array<std::atomic<float>, 16>* telemetryLevels)
    {
        sr = sampleRate > 0.0 ? sampleRate : 44100.0;
        telemetry = telemetryLevels;

        preDelayBuf[0].assign(preDelayCapacity(), SampleType(0));
        preDelayBuf[1].assign(preDelayCapacity(), SampleType(0));
        earlyBuf[0].assign(earlyCapacity(), SampleType(0));
        earlyBuf[1].assign(earlyCapacity(), SampleType(0));

        const double rateScale = sr / 44100.0;
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int s = 0; s < kNumApf; ++s)
            {
                auto len = static_cast<int>(std::llround(kApfBase[s] * rateScale));
                apfLen[ch][s] = juce::jmax(1, len);
                apfBuf[ch][s].assign(static_cast<size_t>(apfLen[ch][s]), SampleType(0));
                apfWrite[ch][s] = 0;
            }
        }
        for (int i = 0; i < kNumLines; ++i)
        {
            fdnBuf[static_cast<size_t>(i)].assign(
                static_cast<size_t>(fdnCapacity(i)), SampleType(0));
            lfoPhase[static_cast<size_t>(i)] = hash01(i, 91) * 2.0 * kPi;
            lfoRateRatio[static_cast<size_t>(i)] = 0.63 + 0.74 * hash01(i, 17);
            lfoOffset[static_cast<size_t>(i)] = hash01(i, 43) * 2.0 * kPi;
            lineDev[static_cast<size_t>(i)] = hash01(i, 77) * 2.0 - 1.0;
        }

        dcCoef = onePoleCoefForCutoff(15.0);
        lpLowCoef = onePoleCoefForCutoff(220.0);
        lpMidCoef = onePoleCoefForCutoff(1800.0);
        lpHighCoef = onePoleCoefForCutoff(6500.0);

        initSmoothers();
        beginBlock(initial);
        snapSmoothers(initial);

        dcState.fill(0.0);
        lpLowState.fill(0.0);
        lpMidState.fill(0.0);
        lpHighState.fill(0.0);
        earlyLpState.fill(0.0);
        preWrite = 0;
        earlyWrite = 0;
        fdnWritePos.fill(0);
        linePeak.fill(0.0);
        prepared = true;
    }

    bool isPrepared() const noexcept { return prepared; }

    void release() noexcept
    {
        for (auto& b : preDelayBuf) { b.clear(); b.shrink_to_fit(); }
        for (auto& b : earlyBuf) { b.clear(); b.shrink_to_fit(); }
        for (auto& row : apfBuf)
            for (auto& b : row) { b.clear(); b.shrink_to_fit(); }
        for (auto& b : fdnBuf) { b.clear(); b.shrink_to_fit(); }
        prepared = false;
    }

    void beginBlock(const EngineControls& controls) noexcept
    {
        predelaySm.setTarget(controls.predelayMs * 0.001 * sr);
        earlyGainSm.setTarget(std::pow(10.0, controls.earlyLevelDb / 20.0));
        earlySoftSm.setTarget(clamp01(controls.earlySoft));
        washSm.setTarget(clamp01(controls.wash));
        decaySm.setTarget(juce::jlimit(0.05, 30.0, controls.decayS));
        sizeSm.setTarget(juce::jlimit(0.5, 2.0, controls.sizeScale));
        dampHighSm.setTarget(clamp01(controls.dampHigh));
        dampMidSm.setTarget(clamp01(controls.dampMid));
        dampLowSm.setTarget(clamp01(controls.dampLow));
        harmonicsSm.setTarget(clamp01(controls.harmonics));
        modDepthSm.setTarget(clamp01(controls.modDepth));
        modRateSm.setTarget(juce::jlimit(0.01, 8.0, controls.modRateHz));
        drySm.setTarget(clamp01(controls.dry));
        wetSm.setTarget(clamp01(controls.wet));

        const double m = clamp01(controls.cardMorph);
        const auto& a = kCards[static_cast<size_t>(clampCardIndex(controls.cardA))];
        const auto& b = kCards[static_cast<size_t>(clampCardIndex(controls.cardB))];
        const auto blend = [m](double fa, double fb) { return (1.0 - m) * fa + m * fb; };

        cardLenSm.setTarget(blend(a.lenScale, b.lenScale));
        cardEarlyTimeSm.setTarget(blend(a.earlyTimeScale, b.earlyTimeScale));
        cardDampHighSm.setTarget(blend(a.dampHighAdd, b.dampHighAdd));
        cardDampMidSm.setTarget(blend(a.dampMidAdd, b.dampMidAdd));
        cardDampLowSm.setTarget(blend(a.dampLowAdd, b.dampLowAdd));
        cardWashSm.setTarget(blend(a.washAdd, b.washAdd));
        cardModSm.setTarget(blend(a.modMul, b.modMul));
        cardHarmSm.setTarget(blend(a.harmAdd, b.harmAdd));
        cardDecaySm.setTarget(blend(a.decayMul, b.decayMul));
        cardLineDevSm.setTarget(blend(a.lineDev, b.lineDev));
        for (int i = 0; i < kNumLines; ++i)
        {
            const double sa = cardSign(clampCardIndex(controls.cardA), i);
            const double sb = cardSign(clampCardIndex(controls.cardB), i);
            signSm[static_cast<size_t>(i)].setTarget((1.0 - m) * sa + m * sb);
        }
        linePeak.fill(0.0);
    }

    void finishBlock() noexcept
    {
        if (telemetry == nullptr)
            return;
        for (int i = 0; i < kNumLines; ++i)
        {
            const auto v = static_cast<float>(juce::jlimit(0.0, 2.0, linePeak[static_cast<size_t>(i)]));
            (*telemetry)[static_cast<size_t>(i)].store(v, std::memory_order_relaxed);
        }
    }

    void processSample(double inLraw, double inRraw,
                       double& outL, double& outR) noexcept
    {
        const double inL = sanitizeInput(inLraw);
        const double inR = sanitizeInput(inRraw);

        // Shared per-sample control values (advanced once, not per channel).
        const double predelaySamples = predelaySm.next();
        const double earlyGain = earlyGainSm.next();
        const double earlySoft = earlySoftSm.next();
        const double washEff = clamp01(washSm.next() + cardWashSm.next());
        const double decayEff = juce::jmax(0.05, decaySm.next() * cardDecaySm.next());
        const double sizeScale = sizeSm.next();
        const double mixLow = 0.90 * clamp01(dampLowSm.next() + cardDampLowSm.next());
        const double mixMid = 0.85 * clamp01(dampMidSm.next() + cardDampMidSm.next());
        const double mixHigh = 0.90 * clamp01(dampHighSm.next() + cardDampHighSm.next());
        const double harmEff = clamp01(harmonicsSm.next() + cardHarmSm.next());
        const double modMul = cardModSm.next();
        const double modDepthEff = clamp01(modDepthSm.next() * modMul);
        const double modRate = modRateSm.next();
        const double dryLin = drySm.next();
        const double wetLin = wetSm.next();
        const double cardLen = cardLenSm.next();
        const double cardEarlyTime = cardEarlyTimeSm.next();
        const double cardLineDev = cardLineDevSm.next();

        // --- pre-delay ring (linear, non-boosting) ---
        const int preCap = static_cast<int>(preDelayBuf[0].size());
        preDelayBuf[0][static_cast<size_t>(preWrite)] = static_cast<SampleType>(inL);
        preDelayBuf[1][static_cast<size_t>(preWrite)] = static_cast<SampleType>(inR);
        const double preL = readLinear(preDelayBuf[0], static_cast<double>(preWrite) - predelaySamples);
        const double preR = readLinear(preDelayBuf[1], static_cast<double>(preWrite) - predelaySamples);
        preWrite = (preWrite + 1) % preCap;

        // --- early lattice (24 taps) ---
        const double earlyL = earlyTapOutput(0, preL, earlyGain, earlySoft, sizeScale, cardEarlyTime);
        const double earlyR = earlyTapOutput(1, preR, earlyGain, earlySoft, sizeScale, cardEarlyTime);

        const double excL = preL + earlyL;
        const double excR = preR + earlyR;

        // --- Schroeder diffuser cascade, convex Wash blend ---
        const double diffL = diffuserOutput(0, excL);
        const double diffR = diffuserOutput(1, excR);
        const double fedL = (1.0 - washEff) * excL + washEff * diffL;
        const double fedR = (1.0 - washEff) * excR + washEff * diffR;

        // --- FDN ---
        std::array<double, kNumLines> feedback {};
        double tapL = 0.0;
        double tapR = 0.0;
        const double modDevMaxSamples = modDepthEff * 0.001 * sr;

        for (int i = 0; i < kNumLines; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const double baseLen = static_cast<double>(PluginProcessor::kFdnBaseLengths[idx])
                                 * (sr / 44100.0) * sizeScale * cardLen
                                 * (1.0 + cardLineDev * lineDev[idx]);

            double& phase = lfoPhase[idx];
            phase += 2.0 * kPi * (modRate * lfoRateRatio[idx]) / sr;
            if (phase >= 2.0 * kPi)
                phase -= 2.0 * kPi;
            const double wander = 0.7 * std::sin(phase)
                                + 0.3 * std::sin(2.7 * phase + lfoOffset[idx]);
            const double readLen = juce::jlimit(2.0,
                                                static_cast<double>(fdnBuf[idx].size()) - 3.0,
                                                baseLen + wander * modDevMaxSamples);

            const double v = boundedState(readCubicBspline(
                fdnBuf[idx], static_cast<double>(fdnWritePos[idx]) - readLen));
            linePeak[idx] = juce::jmax(linePeak[idx], std::abs(v));
            tapL += hadamardSign(kTapRowL, i) * v;
            tapR += hadamardSign(kTapRowR, i) * v;

            // Canonical loop: DC block -> damping cascade -> product -> clip.
            double& dcLp = dcState[idx];
            double damped = v - dcLp;
            dcLp = boundedState(dcLp + dcCoef * (v - dcLp));

            double& lpLow = lpLowState[idx];
            lpLow = boundedState(lpLow + lpLowCoef * (damped - lpLow));
            damped = (1.0 - mixLow) * damped + mixLow * (damped - lpLow);

            double& lpMid = lpMidState[idx];
            lpMid = boundedState(lpMid + lpMidCoef * (damped - lpMid));
            damped = (1.0 - mixMid) * damped + mixMid * lpMid;

            double& lpHigh = lpHighState[idx];
            lpHigh = boundedState(lpHigh + lpHighCoef * (damped - lpHigh));
            damped = (1.0 - mixHigh) * damped + mixHigh * lpHigh;

            const double loopGain = juce::jlimit(0.0, 0.995,
                std::exp(-6.907755278982137 * (baseLen / sr) / decayEff));
            const double product = damped * loopGain * signSm[idx].next();
            feedback[idx] = mineralClip(product, harmEff);
        }

        // Orthogonal Hadamard scatter (energy preserving), /4 normalisation.
        hadamard16(feedback);

        for (int i = 0; i < kNumLines; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const double inj = 0.25 * (hadamardSign(kInjectRowL, i) * fedL
                                     + hadamardSign(kInjectRowR, i) * fedR);
            const double writeVal = boundedState(feedback[idx] + inj);
            const int cap = static_cast<int>(fdnBuf[idx].size());
            fdnBuf[idx][static_cast<size_t>(fdnWritePos[idx])] = static_cast<SampleType>(writeVal);
            fdnWritePos[idx] = (fdnWritePos[idx] + 1) % cap;
        }

        const double wetL = earlyL + 0.25 * tapL;
        const double wetR = earlyR + 0.25 * tapR;
        outL = dryLin * inL + wetLin * wetL;
        outR = dryLin * inR + wetLin * wetR;
    }

private:
    static constexpr int kNumLines = 16;
    static constexpr int kNumCh = 2;
    static constexpr int kNumApf = 4;
    static constexpr int kNumTaps = 12;
    static constexpr std::array<double, kNumApf> kApfBase { 131.0, 181.0, 241.0, 331.0 };
    static constexpr std::array<double, kNumApf> kApfCoef { 0.75, 0.72, 0.69, 0.66 };
    static constexpr int kInjectRowL = 1;
    static constexpr int kInjectRowR = 2;
    static constexpr int kTapRowL = 5;
    static constexpr int kTapRowR = 9;

    // Early tap base times in ms at 44.1 kHz (Size 100 %, card time 1.0).
    static constexpr std::array<double, kNumTaps> kTapMsL {
        1.3, 2.9, 4.9, 7.3, 11.1, 17.3, 23.9, 31.7, 41.9, 54.3, 68.9, 84.1
    };
    static constexpr std::array<double, kNumTaps> kTapMsR {
        1.7, 3.4, 5.6, 8.2, 12.3, 18.9, 26.1, 34.3, 45.1, 58.7, 73.9, 89.7
    };
    // Signed magnitudes; per-channel absolute sum 0.721.
    static constexpr std::array<double, kNumTaps> kTapGain {
        0.170, -0.130, 0.100, -0.080, 0.065, -0.050,
        0.040, -0.032, 0.026, -0.020, 0.016, -0.012
    };

    int preDelayCapacity() const noexcept
    {
        return static_cast<int>(std::ceil(0.260 * sr)) + 8;
    }
    int earlyCapacity() const noexcept
    {
        return static_cast<int>(std::ceil(0.220 * sr)) + 8;
    }
    int fdnCapacity(int line) const noexcept
    {
        const double worst = PluginProcessor::kFdnBaseLengths[static_cast<size_t>(line)]
                           * (sr / 44100.0) * 2.0 * 1.18 * 1.06
                           + 0.002 * sr + 8.0;
        return static_cast<int>(std::ceil(worst));
    }

    double onePoleCoefForCutoff(double hz) const noexcept
    {
        const double clampedHz = juce::jlimit(1.0, 0.45 * sr, hz);
        return 1.0 - std::exp(-2.0 * kPi * clampedHz / sr);
    }

    void initSmoothers() noexcept
    {
        predelaySm.init(0.030, sr);
        earlyGainSm.init(0.020, sr);
        earlySoftSm.init(0.050, sr);
        washSm.init(0.050, sr);
        decaySm.init(0.100, sr);
        sizeSm.init(0.100, sr);
        dampHighSm.init(0.050, sr);
        dampMidSm.init(0.050, sr);
        dampLowSm.init(0.050, sr);
        harmonicsSm.init(0.050, sr);
        modDepthSm.init(0.050, sr);
        modRateSm.init(0.050, sr);
        drySm.init(0.020, sr);
        wetSm.init(0.020, sr);
        cardLenSm.init(0.400, sr);
        cardEarlyTimeSm.init(0.400, sr);
        cardDampHighSm.init(0.400, sr);
        cardDampMidSm.init(0.400, sr);
        cardDampLowSm.init(0.400, sr);
        cardWashSm.init(0.400, sr);
        cardModSm.init(0.400, sr);
        cardHarmSm.init(0.400, sr);
        cardDecaySm.init(0.400, sr);
        cardLineDevSm.init(0.400, sr);
        for (auto& s : signSm)
            s.init(0.400, sr);
    }

    void snapSmoothers(const EngineControls& c) noexcept
    {
        predelaySm.snap(predelaySm.target);
        earlyGainSm.snap(earlyGainSm.target);
        earlySoftSm.snap(earlySoftSm.target);
        washSm.snap(washSm.target);
        decaySm.snap(decaySm.target);
        sizeSm.snap(sizeSm.target);
        dampHighSm.snap(dampHighSm.target);
        dampMidSm.snap(dampMidSm.target);
        dampLowSm.snap(dampLowSm.target);
        harmonicsSm.snap(harmonicsSm.target);
        modDepthSm.snap(modDepthSm.target);
        modRateSm.snap(modRateSm.target);
        drySm.snap(drySm.target);
        wetSm.snap(wetSm.target);
        cardLenSm.snap(cardLenSm.target);
        cardEarlyTimeSm.snap(cardEarlyTimeSm.target);
        cardDampHighSm.snap(cardDampHighSm.target);
        cardDampMidSm.snap(cardDampMidSm.target);
        cardDampLowSm.snap(cardDampLowSm.target);
        cardWashSm.snap(cardWashSm.target);
        cardModSm.snap(cardModSm.target);
        cardHarmSm.snap(cardHarmSm.target);
        cardDecaySm.snap(cardDecaySm.target);
        cardLineDevSm.snap(cardLineDevSm.target);
        for (auto& s : signSm)
            s.snap(s.target);
        juce::ignoreUnused(c);
    }

    static double readLinear(const std::vector<SampleType>& buf, double readPos) noexcept
    {
        const auto cap = static_cast<int>(buf.size());
        if (cap <= 0)
            return 0.0;
        double p = std::fmod(readPos, static_cast<double>(cap));
        if (p < 0.0)
            p += static_cast<double>(cap);
        const auto idx = static_cast<int>(p);
        const double frac = p - static_cast<double>(idx);
        const double a = static_cast<double>(buf[static_cast<size_t>(idx)]);
        const double b = static_cast<double>(buf[static_cast<size_t>((idx + 1) % cap)]);
        return (1.0 - frac) * a + frac * b;
    }

    // Cubic B-spline: weights >= 0 and sum to 1 (non-boosting).
    static double readCubicBspline(const std::vector<SampleType>& buf, double readPos) noexcept
    {
        const auto cap = static_cast<int>(buf.size());
        if (cap <= 0)
            return 0.0;
        double p = std::fmod(readPos, static_cast<double>(cap));
        if (p < 0.0)
            p += static_cast<double>(cap);
        const auto idx = static_cast<int>(p);
        const double f = p - static_cast<double>(idx);
        const double f2 = f * f;
        const double f3 = f2 * f;
        const double w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
        const double w1 = (3.0 * f3 - 6.0 * f2 + 4.0) / 6.0;
        const double w2 = (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) / 6.0;
        const double w3 = f3 / 6.0;
        const auto at = [&buf, cap](int index)
        {
            int wrapped = index % cap;
            if (wrapped < 0)
                wrapped += cap;
            return static_cast<double>(buf[static_cast<size_t>(wrapped)]);
        };
        return w0 * at(idx - 1) + w1 * at(idx) + w2 * at(idx + 1) + w3 * at(idx + 2);
    }

    double earlyTapOutput(int ch, double input, double earlyGain, double earlySoft,
                          double sizeScale, double cardEarlyTime) noexcept
    {
        auto& buf = earlyBuf[static_cast<size_t>(ch)];
        const int cap = static_cast<int>(buf.size());
        buf[static_cast<size_t>(earlyWrite)] = static_cast<SampleType>(input);

        const double cutoffHz = juce::jlimit(20.0, 0.45 * sr,
            std::exp(std::log(16000.0) + earlySoft * (std::log(900.0) - std::log(16000.0))));
        const double alpha = 1.0 - std::exp(-2.0 * kPi * cutoffHz / sr);

        double sum = 0.0;
        const double itdSign = (ch == 0) ? -1.0 : 1.0;
        for (int t = 0; t < kNumTaps; ++t)
        {
            const double baseMs = (ch == 0 ? kTapMsL : kTapMsR)[static_cast<size_t>(t)];
            const double itdMs = itdSign * (0.10 + 0.04 * static_cast<double>(t));
            const double delaySamples = juce::jmax(1.0,
                (baseMs * cardEarlyTime + itdMs) * sizeScale * 0.001 * sr);
            const double v = readLinear(buf, static_cast<double>(earlyWrite) - delaySamples);
            double& lp = earlyLpState[static_cast<size_t>(ch * kNumTaps + t)];
            lp = boundedState(lp + alpha * (v - lp));
            double sign = kTapGain[static_cast<size_t>(t)];
            if (ch == 1 && (t % 3) == 0)
                sign = -sign;
            sum += sign * lp;
        }

        if (ch == 1)
            earlyWrite = (earlyWrite + 1) % juce::jmax(1, cap);
        return earlyGain * sum;
    }

    double diffuserOutput(int ch, double input) noexcept
    {
        double x = input;
        for (int s = 0; s < kNumApf; ++s)
        {
            auto& buf = apfBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)];
            const int len = apfLen[static_cast<size_t>(ch)][static_cast<size_t>(s)];
            int& wpos = apfWrite[static_cast<size_t>(ch)][static_cast<size_t>(s)];
            const double g = kApfCoef[static_cast<size_t>(s)];
            const double delayed = static_cast<double>(buf[static_cast<size_t>(wpos)]);
            const double out = boundedState(-g * x + delayed);
            const double stateVal = boundedState(x + g * out);
            buf[static_cast<size_t>(wpos)] = static_cast<SampleType>(stateVal);
            wpos = (wpos + 1) % len;
            x = out;
        }
        return x;
    }

    // Mineral soft-clip of the feedback product (DESIGN §3.2): asymmetric
    // ceiling, slope sech^2 <= 1 everywhere and exactly 1 at p = 0.
    static double mineralClip(double p, double h) noexcept
    {
        const double d = 1.0 + 3.0 * h;
        const double ceiling = (p >= 0.0) ? 0.5 : 0.5 * (1.0 - 0.30 * h);
        return (ceiling / d) * std::tanh(d * p / ceiling);
    }

    static void hadamard16(std::array<double, kNumLines>& v) noexcept
    {
        for (int step = 1; step < kNumLines; step *= 2)
        {
            for (int base = 0; base < kNumLines; base += step * 2)
            {
                for (int k = 0; k < step; ++k)
                {
                    const double u = v[static_cast<size_t>(base + k)];
                    const double w = v[static_cast<size_t>(base + k + step)];
                    v[static_cast<size_t>(base + k)] = u + w;
                    v[static_cast<size_t>(base + k + step)] = u - w;
                }
            }
        }
        for (auto& x : v)
            x *= 0.25;
    }

    double sr = 44100.0;
    bool prepared = false;
    std::array<std::atomic<float>, 16>* telemetry = nullptr;

    std::array<std::vector<SampleType>, kNumCh> preDelayBuf {};
    std::array<std::vector<SampleType>, kNumCh> earlyBuf {};
    std::array<std::array<std::vector<SampleType>, kNumApf>, kNumCh> apfBuf {};
    std::array<std::array<int, kNumApf>, kNumCh> apfLen {};
    std::array<std::array<int, kNumApf>, kNumCh> apfWrite {};
    std::array<std::vector<SampleType>, kNumLines> fdnBuf {};

    int preWrite = 0;
    int earlyWrite = 0;
    std::array<int, kNumLines> fdnWritePos {};

    double dcCoef = 0.0;
    double lpLowCoef = 0.0;
    double lpMidCoef = 0.0;
    double lpHighCoef = 0.0;

    std::array<double, kNumLines> dcState {};
    std::array<double, kNumLines> lpLowState {};
    std::array<double, kNumLines> lpMidState {};
    std::array<double, kNumLines> lpHighState {};
    std::array<double, kNumCh * kNumTaps> earlyLpState {};
    std::array<double, kNumLines> lfoPhase {};
    std::array<double, kNumLines> lfoRateRatio {};
    std::array<double, kNumLines> lfoOffset {};
    std::array<double, kNumLines> lineDev {};
    std::array<double, kNumLines> linePeak {};

    OnePole predelaySm, earlyGainSm, earlySoftSm, washSm, decaySm, sizeSm;
    OnePole dampHighSm, dampMidSm, dampLowSm, harmonicsSm, modDepthSm, modRateSm;
    OnePole drySm, wetSm;
    OnePole cardLenSm, cardEarlyTimeSm, cardDampHighSm, cardDampMidSm, cardDampLowSm;
    OnePole cardWashSm, cardModSm, cardHarmSm, cardDecaySm, cardLineDevSm;
    std::array<OnePole, kNumLines> signSm {};
};

namespace
{

juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });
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
        });
}

juce::AudioParameterFloatAttributes decibelAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? juce::String("+") : juce::String())
                 + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });
}

juce::AudioParameterFloatAttributes secondAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });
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
        });
}

const juce::StringArray& cardChoiceNames()
{
    static const juce::StringArray names {
        "Jan Matsu", "Feb Ume", "Mar Sakura", "Apr Fuji",
        "May Ayame", "Jun Botan", "Jul Hagio", "Aug Susuki",
        "Sep Kiku", "Oct Momiji", "Nov Yanagi", "Dec Kiri"
    };
    return names;
}

} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& level : fdnLineLevels)
        level.store(0.0f, std::memory_order_relaxed);

    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "registration", "Registration Notch", "|");
        auto predelayRange = juce::NormalisableRange<float>(0.0f, 250.0f, 0.1f);
        predelayRange.setSkewForCentre(25.0f);
        auto predelay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("predelay", 1), "Pre-Delay", predelayRange, 12.0f,
            millisecondAttributes());
        predelayParam = predelay.get();
        group->addChild(std::move(predelay));

        auto earlyLevel = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("earlylevel", 1), "Early Level",
            juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f), -12.0f,
            decibelAttributes());
        earlyLevelParam = earlyLevel.get();
        group->addChild(std::move(earlyLevel));

        auto earlySoft = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("earlysoft", 1), "Early Soft",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 30.0f,
            percentAttributes());
        earlySoftParam = earlySoft.get();
        group->addChild(std::move(earlySoft));
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "bokashi", "Bokashi in Code", "|");
        auto wash = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wash", 1), "Wash",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 65.0f,
            percentAttributes());
        washParam = wash.get();
        group->addChild(std::move(wash));

        auto decayRange = juce::NormalisableRange<float>(0.2f, 12.0f, 0.01f);
        decayRange.setSkewForCentre(2.8f);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", decayRange, 2.8f,
            secondAttributes());
        decayParam = decay.get();
        group->addChild(std::move(decay));

        auto sizeRange = juce::NormalisableRange<float>(50.0f, 200.0f, 0.1f);
        sizeRange.setSkewForCentre(100.0f);
        auto size = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("size", 1), "Size", sizeRange, 100.0f,
            percentAttributes());
        sizeParam = size.get();
        group->addChild(std::move(size));
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "absorbency", "Absorbency of Paper", "|");
        const auto makePct = [&group, this](const char* id, const char* name,
                                            float def, juce::AudioParameterFloat*& out)
        {
            auto param = std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID(id, 1), name,
                juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), def,
                percentAttributes());
            out = param.get();
            group->addChild(std::move(param));
        };
        makePct("damphigh", "Damp High", 45.0f, dampHighParam);
        makePct("dampmid", "Damp Mid", 20.0f, dampMidParam);
        makePct("damplow", "Damp Low", 15.0f, dampLowParam);
        makePct("harmonics", "Harmonics", 15.0f, harmonicsParam);
        makePct("moddepth", "Mod Depth", 25.0f, modDepthParam);

        auto modRateRange = juce::NormalisableRange<float>(0.05f, 4.0f, 0.01f);
        modRateRange.setSkewForCentre(0.35f);
        auto modRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("modrate", 1), "Mod Rate", modRateRange, 0.35f,
            hertzAttributes());
        modRateParam = modRate.get();
        group->addChild(std::move(modRate));

        makePct("dry", "Dry", 100.0f, dryParam);
        makePct("wet", "Wet", 80.0f, wetParam);
        addParameterGroup(std::move(group));
    }
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "cards", "Twelve Cards", "|");
        auto cardA = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("card_a", 1), "Card A", cardChoiceNames(), 0);
        cardAParam = cardA.get();
        group->addChild(std::move(cardA));

        auto cardB = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("card_b", 1), "Card B", cardChoiceNames(), 10);
        cardBParam = cardB.get();
        group->addChild(std::move(cardB));

        auto morph = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("cardmorph", 1), "Morph",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
            percentAttributes());
        cardMorphParam = morph.get();
        group->addChild(std::move(morph));
        addParameterGroup(std::move(group));
    }
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }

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

double PluginProcessor::getTailLengthSeconds() const { return 18.0; }

int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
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
EngineControls readControlsFrom(juce::AudioParameterFloat* predelay,
                                juce::AudioParameterFloat* earlyLevel,
                                juce::AudioParameterFloat* earlySoft,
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
                                juce::AudioParameterChoice* cardA,
                                juce::AudioParameterChoice* cardB,
                                juce::AudioParameterFloat* cardMorph)
{
    EngineControls c;
    c.predelayMs = loadRaw(predelay, 12.0, 0.0, 250.0);
    c.earlyLevelDb = loadRaw(earlyLevel, -12.0, -60.0, 6.0);
    c.earlySoft = loadRaw(earlySoft, 30.0, 0.0, 100.0) / 100.0;
    c.wash = loadRaw(wash, 65.0, 0.0, 100.0) / 100.0;
    c.decayS = loadRaw(decay, 2.8, 0.2, 12.0);
    c.sizeScale = loadRaw(size, 100.0, 50.0, 200.0) / 100.0;
    c.dampHigh = loadRaw(dampHigh, 45.0, 0.0, 100.0) / 100.0;
    c.dampMid = loadRaw(dampMid, 20.0, 0.0, 100.0) / 100.0;
    c.dampLow = loadRaw(dampLow, 15.0, 0.0, 100.0) / 100.0;
    c.harmonics = loadRaw(harmonics, 15.0, 0.0, 100.0) / 100.0;
    c.modDepth = loadRaw(modDepth, 25.0, 0.0, 100.0) / 100.0;
    c.modRateHz = loadRaw(modRate, 0.35, 0.05, 4.0);
    c.dry = loadRaw(dry, 100.0, 0.0, 100.0) / 100.0;
    c.wet = loadRaw(wet, 80.0, 0.0, 100.0) / 100.0;
    c.cardA = loadChoice(cardA, 0, 0, 11);
    c.cardB = loadChoice(cardB, 10, 0, 11);
    c.cardMorph = loadRaw(cardMorph, 0.0, 0.0, 100.0) / 100.0;
    return c;
}
} // namespace

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    const auto controls = readControlsFrom(predelayParam, earlyLevelParam,
        earlySoftParam, washParam, decayParam, sizeParam, dampHighParam, dampMidParam,
        dampLowParam, harmonicsParam, modDepthParam, modRateParam, dryParam, wetParam,
        cardAParam, cardBParam, cardMorphParam);

    if (! engineFloat)
        engineFloat = std::make_unique<YoinEngine<float>>();
    if (! engineDouble)
        engineDouble = std::make_unique<YoinEngine<double>>();
    engineFloat->prepare(sampleRate, controls, &fdnLineLevels);
    engineDouble->prepare(sampleRate, controls, &fdnLineLevels);
    enginesPrepared = true;
}

void PluginProcessor::releaseResources()
{
    if (engineFloat)
        engineFloat->release();
    if (engineDouble)
        engineDouble->release();
    enginesPrepared = false;
    for (auto& level : fdnLineLevels)
        level.store(0.0f, std::memory_order_relaxed);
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

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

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

    const bool isMono = (numChannels == 1);

    if (! enginesPrepared || ! engineFloat || ! engineDouble)
    {
        // Hosts always prepare first; degrade to a guarded pass-through so
        // an unprepared render can never blast or poison state.
        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* out = mainOutput.getWritePointer(ch);
            const auto* in = mainInput.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                out[i] = static_cast<SampleType>(safetyClamp(sanitizeInput(
                    static_cast<double>(in[i]))));
        }
        return;
    }

    const auto controls = readControlsFrom(predelayParam, earlyLevelParam,
        earlySoftParam, washParam, decayParam, sizeParam, dampHighParam, dampMidParam,
        dampLowParam, harmonicsParam, modDepthParam, modRateParam, dryParam, wetParam,
        cardAParam, cardBParam, cardMorphParam);

    auto* outL = mainOutput.getWritePointer(0);
    const auto* inL = mainInput.getReadPointer(0);
    auto* outR = (numChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;
    const auto* inR = (numChannels > 1) ? mainInput.getReadPointer(1) : inL;

    YoinEngine<SampleType>* engine = nullptr;
    if constexpr (std::is_same_v<SampleType, float>)
        engine = engineFloat.get();
    else
        engine = engineDouble.get();

    engine->beginBlock(controls);
    for (int i = 0; i < numSamples; ++i)
    {
        const double sampleL = static_cast<double>(inL[i]);
        const double sampleR = static_cast<double>(inR[i]);
        double oL = 0.0;
        double oR = 0.0;
        engine->processSample(sampleL, sampleR, oL, oR);
        if (isMono)
        {
            outL[i] = static_cast<SampleType>(safetyClamp(0.5 * (oL + oR)));
        }
        else
        {
            outL[i] = static_cast<SampleType>(safetyClamp(oL));
            outR[i] = static_cast<SampleType>(safetyClamp(oR));
        }
    }
    engine->finishBlock();
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                   juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer,
                                   juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;
    processAudio(buffer);
}

bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
    for (auto* p : getParameters())
    {
        const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(p);
        if (withId == nullptr)
            continue;
        if (const auto* f = dynamic_cast<const juce::AudioParameterFloat*>(p))
            xml->setAttribute(withId->paramID, static_cast<double>(f->get()));
        else if (const auto* c = dynamic_cast<const juce::AudioParameterChoice*>(p))
            xml->setAttribute(withId->paramID, c->getIndex());
        else if (const auto* b = dynamic_cast<const juce::AudioParameterBool*>(p))
            xml->setAttribute(withId->paramID, b->get() ? 1 : 0);
        else if (const auto* ip = dynamic_cast<const juce::AudioParameterInt*>(p))
            xml->setAttribute(withId->paramID, static_cast<int>(*ip));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    // Corrupt state degrades to clamped/default values, never to a blast:
    // every loaded value is clamped to its legal range (DESIGN G1).
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || ! xmlState->hasTagName("yoinreverb"))
        return;

    for (auto* p : getParameters())
    {
        const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(p);
        if (withId == nullptr || ! xmlState->hasAttribute(withId->paramID))
            continue;

        p->beginChangeGesture();
        if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
        {
            const auto range = f->getNormalisableRange();
            const double raw = xmlState->getDoubleAttribute(withId->paramID,
                                                            static_cast<double>(f->get()));
            const double clamped = juce::jlimit(static_cast<double>(range.start),
                                                static_cast<double>(range.end), raw);
            p->setValueNotifyingHost(range.convertTo0to1(static_cast<float>(clamped)));
        }
        else if (auto* c = dynamic_cast<juce::AudioParameterChoice*>(p))
        {
            const int count = static_cast<int>(c->choices.size());
            const int idx = juce::jlimit(0, juce::jmax(0, count - 1),
                                         xmlState->getIntAttribute(withId->paramID, c->getIndex()));
            const float normalised = (count > 1)
                ? static_cast<float>(idx) / static_cast<float>(count - 1) : 0.0f;
            p->setValueNotifyingHost(normalised);
        }
        else if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
        {
            p->setValueNotifyingHost(xmlState->getIntAttribute(withId->paramID, b->get() ? 1 : 0) != 0 ? 1.0f : 0.0f);
        }
        else if (auto* ip = dynamic_cast<juce::AudioParameterInt*>(p))
        {
            const auto range = ip->getNormalisableRange();
            const int raw = xmlState->getIntAttribute(withId->paramID, static_cast<int>(*ip));
            const int clamped = juce::jlimit(static_cast<int>(range.start),
                                             static_cast<int>(range.end), raw);
            p->setValueNotifyingHost(range.convertTo0to1(clamped));
        }
        p->endChangeGesture();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
