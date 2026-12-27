#pragma once

// GlassChoir DSP core. Pure C++20, no JUCE dependency (the headless tests
// compile this header on its own), following docs/architecture-layers.md.
//
// A bank of tuned glass-bowl resonators excited by the input: 13 notes
// (root + tuning table) x 3 inharmonic bowl partials x 2 beating-pair
// members, per channel. Each resonator is a topology-preserving-transform
// (TPT) state-variable bandpass after Simper/Cytomic:
//   g = tan(pi*f/fs), k = 1/Q, a1 = 1/(1+g*(g+k)), a2 = g*a1, a3 = g*a2
// with the exciter scaled by k so the bandpass peak gain is unity.
// Q is derived from the Glow T60 time at constant absolute bandwidth, so
// every resonator decays 60 dB in about Glow seconds at any pitch.
// See plugins/GlassChoir/DESIGN.md for sources, the gain map, and the
// loop-energy argument. All recursive state is double (docs/realtime-
// safety-rules.md); no allocation, locks, or system calls in process().

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace glasschoir
{

inline constexpr int kNumNotes = 13;
inline constexpr int kNumPartials = 3;
inline constexpr int kNumPair = 2;
inline constexpr int kNumChannels = 2;
inline constexpr int kNumTunings = 7;

// Bowl partial ratios to the (2,0) fundamental (thin-ring mode formula,
// Terwagne & Bush; see DESIGN.md §1) and their DESIGN weights.
inline constexpr std::array<double, kNumPartials> kPartialRatios { 1.0, 2.828, 5.423 };
inline constexpr std::array<double, kNumPartials> kPartialWeights { 1.0, 0.38, 0.15 };

struct Tuning
{
    const char* name;
    std::array<double, kNumNotes> semitones;
};

// Order is saved state (the Tuning choice index) — frozen at release.
inline constexpr std::array<Tuning, kNumTunings> kTunings
{ {
    { "Harmonic",           { 0.0, 12.0, 19.01955, 24.0, 27.863137, 31.01955, 33.688259, 36.0, 38.0391, 39.863137, 41.513179, 43.01955, 44.405277 } },
    { "Major",              { 0.0, 4.0, 7.0, 12.0, 16.0, 19.0, 24.0, 28.0, 31.0, 36.0, 40.0, 43.0, 48.0 } },
    { "Minor",              { 0.0, 3.0, 7.0, 12.0, 15.0, 19.0, 24.0, 27.0, 31.0, 36.0, 39.0, 43.0, 48.0 } },
    { "Major Pentatonic",   { 0.0, 2.0, 4.0, 7.0, 9.0, 12.0, 14.0, 16.0, 19.0, 21.0, 24.0, 26.0, 28.0 } },
    { "Minor Pentatonic",   { 0.0, 3.0, 5.0, 7.0, 10.0, 12.0, 15.0, 17.0, 19.0, 22.0, 24.0, 27.0, 29.0 } },
    { "Whole Tone",         { 0.0, 2.0, 4.0, 6.0, 8.0, 10.0, 12.0, 14.0, 16.0, 18.0, 20.0, 22.0, 24.0 } },
    { "Chromatic",          { 0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 11.0, 12.0 } },
} };

// Control values in physical units, converted once per block by the
// processor (dB -> linear gains, % -> 0..1, note/scale indices).
struct Params
{
    double inputGain = 1.0;   // linear
    double bow01 = 0.35;      // 0..1
    double glowSec = 2.5;     // T60 seconds, 0.1..8
    int rootMidi = 48;        // 36..84
    int tuningIndex = 3;      // index into kTunings
    double spread01 = 0.35;   // 0..1
    double colourDb = 0.0;    // -12..+12, per-partial tilt in dB
    double mix01 = 0.6;       // 0..1, 0 = dry, 1 = wet
    double outputGain = 1.0;  // linear
};

namespace detail
{

inline bool finitePattern(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

// Range-check sanitisation: safe under /fp:fast, unlike isnan/isinf.
inline double sanitise(double x, double lo, double hi, double fallback) noexcept
{
    return (x >= lo && x <= hi) ? x : fallback;
}

// Resonator state guard (DESIGN.md §3): non-finite patterns zero the
// state, finite overshoot clamps to the ±2 ceiling.
inline double sanitiseState(double x) noexcept
{
    if (!finitePattern(x))
        return 0.0;
    return std::clamp(x, -2.0, 2.0);
}

inline Params sanitiseParams(const Params& p) noexcept
{
    Params q;
    q.inputGain = sanitise(p.inputGain, 0.0, 2.0, 1.0);
    q.bow01 = sanitise(p.bow01, 0.0, 1.0, 0.35);
    q.glowSec = sanitise(p.glowSec, 0.1, 8.0, 2.5);
    q.rootMidi = std::clamp(p.rootMidi, 36, 84);
    q.tuningIndex = std::clamp(p.tuningIndex, 0, kNumTunings - 1);
    q.spread01 = sanitise(p.spread01, 0.0, 1.0, 0.35);
    q.colourDb = sanitise(p.colourDb, -12.0, 12.0, 0.0);
    q.mix01 = sanitise(p.mix01, 0.0, 1.0, 0.6);
    q.outputGain = sanitise(p.outputGain, 0.0, 2.0, 1.0);
    return q;
}

} // namespace detail

class Engine
{
public:
    void prepare(double sampleRate) noexcept
    {
        const double sr = detail::sanitise(sampleRate, 8000.0, 768000.0, 44100.0);
        sampleRate_ = sr;
        smoothCoeff_ = 1.0 - std::exp(-1.0 / (0.007 * sr));
        glideCoeff_ = 1.0 - std::exp(-1.0 / (0.030 * sr));
        bowLpCoeff_ = 1.0 - std::exp(-2.0 * kPi * 3200.0 / sr);
        bowSatDenom_ = std::tanh(1.6);
        double sq = 0.0;
        for (int i = 0; i < kNumNotes; ++i)
        {
            noteWeights_[static_cast<size_t>(i)] = 1.0 / std::sqrt(1.0 + 0.45 * static_cast<double>(i));
            sq += noteWeights_[static_cast<size_t>(i)] * noteWeights_[static_cast<size_t>(i)];
        }
        noteSq_ = sq;
        prepared_ = true;
        smoothedInit_ = false;
        freqInit_ = false;
        clearState();
    }

    // Zeroes all DSP state and snaps the smoothers to the given values,
    // so a reset leaves the engine silent with no startup ramp.
    void reset(const Params& params) noexcept
    {
        clearState();
        freqInit_ = false;
        snapSmoothers(detail::sanitiseParams(params));
        smoothedInit_ = true;
    }

    double sampleRate() const noexcept { return sampleRate_; }

    template <typename T>
    void processBlock(T* const* channels, int numChannels, int numSamples, const Params& rawParams) noexcept
    {
        if (!prepared_ || channels == nullptr || numSamples <= 0)
            return;

        const Params target = detail::sanitiseParams(rawParams);
        if (!smoothedInit_)
        {
            snapSmoothers(target);
            smoothedInit_ = true;
        }

        const int chans = std::clamp(numChannels, 1, kNumChannels);
        const double rootHz = 440.0 * std::exp2((static_cast<double>(target.rootMidi) - 69.0) / 12.0);
        const auto& semis = kTunings[static_cast<size_t>(target.tuningIndex)].semitones;
        const double maxFreq = 0.45 * sampleRate_;

        for (int n = 0; n < numSamples; ++n)
        {
            advanceSmoothers(target);

            const double tilt = (colourDb_ == 0.0) ? 1.0 : std::pow(10.0, colourDb_ / 20.0);
            const std::array<double, kNumPartials> tiltPow { 1.0, tilt, tilt * tilt };
            double partSq = 0.0;
            for (int p = 0; p < kNumPartials; ++p)
            {
                const double w = kPartialWeights[static_cast<size_t>(p)] * tiltPow[static_cast<size_t>(p)];
                partSq += w * w;
            }
            const double norm = std::sqrt(noteSq_ * partSq / 2.0);
            const double comp = std::clamp(std::sqrt(glowSec_ / 0.35), 1.0, 5.0);
            const double wetScale = 0.25 * comp / norm;
            const double rightDetune = std::exp2(spread01_ * 8.0 / 1200.0);

            for (int ch = 0; ch < chans; ++ch)
            {
                const double dryRaw = static_cast<double>(channels[ch][n]);
                const double dry = (dryRaw >= -4.0 && dryRaw <= 4.0) ? dryRaw : 0.0;

                double exciterIn = std::clamp(dry * inputGain_, -1.0, 1.0);
                double& lp = bowLp_[static_cast<size_t>(ch)];
                lp = detail::sanitiseState(lp + (exciterIn - lp) * bowLpCoeff_);
                const double bowed = std::tanh(1.6 * lp) / bowSatDenom_;
                const double exciter = (1.0 - bow01_) * exciterIn + bow01_ * bowed;

                double sum = 0.0;
                const double chanDetune = (ch == 1) ? rightDetune : 1.0;
                for (int i = 0; i < kNumNotes; ++i)
                {
                    const double baseHz = rootHz * std::exp2(semis[static_cast<size_t>(i)] / 12.0) * chanDetune;
                    const double noteW = noteWeights_[static_cast<size_t>(i)];
                    for (int p = 0; p < kNumPartials; ++p)
                    {
                        const double partialHz = baseHz * kPartialRatios[static_cast<size_t>(p)];
                        const double splitHz = std::min({ spread01_ * 5.0 * std::sqrt(partialHz / 440.0),
                                                          0.03 * partialHz, 8.0 });
                        const double weightBase = noteW * kPartialWeights[static_cast<size_t>(p)]
                                                * tiltPow[static_cast<size_t>(p)] * 0.5;
                        for (int m = 0; m < kNumPair; ++m)
                        {
                            const double targetHz = partialHz + (m == 0 ? -0.5 : 0.5) * splitHz;
                            Resonator& r = resonators_[static_cast<size_t>(ch)][static_cast<size_t>(i)]
                                                            [static_cast<size_t>(p)][static_cast<size_t>(m)];
                            sum += weightBase * r.tick(exciter, targetHz, glowSec_, sampleRate_, maxFreq,
                                                       glideCoeff_, freqInit_);
                        }
                    }
                }
                if (!freqInit_)
                    freqInit_ = true;

                const double wet = wetScale * sum;
                const double pre = (mix01_ == 0.0) ? dry
                                 : (mix01_ == 1.0) ? wet
                                 : (1.0 - mix01_) * dry + mix01_ * wet;
                double out = pre * outputGain_;
                out = (out >= -2.0 && out <= 2.0) ? out : (out > 2.0 ? 2.0 : (out < -2.0 ? -2.0 : 0.0));
                channels[ch][n] = static_cast<T>(out);
            }
        }
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kLn1000 = 6.907755278982137;

    struct Resonator
    {
        double s1 = 0.0, s2 = 0.0;
        double a1 = 0.0, a2 = 0.0, a3 = 0.0, k = 0.0;
        double cachedFreq = 0.0, cachedQ = 0.0;
        bool coeffValid = false;
        double freq = 0.0;
        double weight = 1.0;

        double tick(double exciter, double targetHz, double glowSec, double sampleRate,
                    double maxFreq, double glideCoeff, bool freqInit) noexcept
        {
            const double gateTarget = (targetHz >= 20.0 && targetHz <= maxFreq) ? 1.0 : 0.0;

            // Frequency glide (30 ms): retunes from Root/Tuning never step.
            if (!freqInit || freq <= 0.0)
            {
                freq = targetHz;
                weight = gateTarget;
            }
            else
            {
                freq += (targetHz - freq) * glideCoeff;
                if (std::abs(targetHz - freq) < 1e-9 * std::abs(targetHz))
                    freq = targetHz;
            }

            weight += (gateTarget - weight) * glideCoeff;
            if (std::abs(gateTarget - weight) < 1e-9)
                weight = gateTarget;

            const double coeffFreq = std::clamp(freq, 10.0, maxFreq);
            const double q = std::clamp(kPi * coeffFreq * glowSec / kLn1000, 0.71, 500.0);

            if (!coeffValid
                || std::abs(coeffFreq - cachedFreq) > 1e-7 * std::abs(cachedFreq)
                || std::abs(q - cachedQ) > 1e-7 * std::abs(cachedQ))
            {
                const double g = std::tan(kPi * coeffFreq / sampleRate);
                k = 1.0 / q;
                a1 = 1.0 / (1.0 + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;
                cachedFreq = coeffFreq;
                cachedQ = q;
                coeffValid = true;
            }

            const double v = exciter * k - s2;
            const double yb = a1 * s1 + a2 * v;
            const double yl = s2 + a2 * s1 + a3 * v;
            s1 = detail::sanitiseState(2.0 * yb - s1);
            s2 = detail::sanitiseState(2.0 * yl - s2);

            // On a sanitiser reset the audible output of this tick is void.
            const double gated = (s1 == 0.0 && s2 == 0.0 && (exciter * k) != 0.0
                                  && !detail::finitePattern(yb)) ? 0.0 : yb;
            return weight * gated;
        }

        void clear() noexcept
        {
            s1 = s2 = 0.0;
            coeffValid = false;
            freq = 0.0;
            weight = 1.0;
        }
    };

    void clearState() noexcept
    {
        for (auto& byChannel : resonators_)
            for (auto& byNote : byChannel)
                for (auto& byPartial : byNote)
                    for (auto& r : byPartial)
                        r.clear();
        bowLp_ = { 0.0, 0.0 };
    }

    void snapSmoothers(const Params& p) noexcept
    {
        inputGain_ = p.inputGain;
        bow01_ = p.bow01;
        glowSec_ = p.glowSec;
        spread01_ = p.spread01;
        colourDb_ = p.colourDb;
        mix01_ = p.mix01;
        outputGain_ = p.outputGain;
    }

    void advanceSmoothers(const Params& target) noexcept
    {
        const auto step = [this](double& state, double to) noexcept
        {
            state += (to - state) * smoothCoeff_;
            if (std::abs(to - state) < 1e-9)
                state = to;
        };
        step(inputGain_, target.inputGain);
        step(bow01_, target.bow01);
        step(glowSec_, target.glowSec);
        step(spread01_, target.spread01);
        step(colourDb_, target.colourDb);
        step(mix01_, target.mix01);
        step(outputGain_, target.outputGain);
    }

    std::array<std::array<std::array<std::array<Resonator, kNumPair>, kNumPartials>, kNumNotes>, kNumChannels> resonators_ {};
    std::array<double, kNumChannels> bowLp_ { 0.0, 0.0 };
    std::array<double, kNumNotes> noteWeights_ {};
    double noteSq_ = 0.0;
    double sampleRate_ = 44100.0;
    double smoothCoeff_ = 0.0, glideCoeff_ = 0.0, bowLpCoeff_ = 0.0, bowSatDenom_ = 1.0;
    double inputGain_ = 1.0, bow01_ = 0.35, glowSec_ = 2.5, spread01_ = 0.35;
    double colourDb_ = 0.0, mix01_ = 0.6, outputGain_ = 1.0;
    bool prepared_ = false, smoothedInit_ = false, freqInit_ = false;
};

} // namespace glasschoir
