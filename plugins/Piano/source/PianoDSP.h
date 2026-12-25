#pragma once

// Piano voice engine: additive synthesis with stiff-string inharmonicity,
// per-partial exponential decay, hammer-noise attack, pitch-based stereo
// placement, sustain pedal, and a Schroeder reverb. JUCE-free (stdlib only)
// so the headless DSP suite compiles with plain g++; internal state is
// double on both the float and double paths (phase and decay state lose
// resolution in float at high sample rates).

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#endif
#include <type_traits>
#include <vector>

namespace piano
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kCombFeedback = 0.7;
// A partial below this amplitude (-80 dBFS relative to full scale) is inaudible
// and its voice is freed; this is what bounds the natural decay tail.
constexpr double kInaudibleAmp = 1.0e-4;
// Ceiling on a single note's decay time constant (seconds). Real pianos vary
// by pitch but no acoustic string rings for minutes; this keeps the longest
// audible tail around 12 s, which matches a concert grand with the pedal down.
constexpr double kMaxNoteTauSeconds = 1.3;

template <typename T>
inline bool isFiniteValue(T value) noexcept
{
    using Bits = std::conditional_t<std::is_same_v<T, float>, std::uint32_t, std::uint64_t>;
    constexpr Bits exponentMask = std::is_same_v<T, float>
        ? static_cast<Bits>(0x7f800000u)
        : static_cast<Bits>(0x7ff0000000000000ull);
    return (std::bit_cast<Bits>(value) & exponentMask) != exponentMask;
}

template <typename T>
inline T finiteOr(T value, T fallback) noexcept
{
    return isFiniteValue(value) ? value : fallback;
}

// Bitwise/magnitude sanitisation (never std::isnan under /fp:fast).
template <typename T>
inline T boundedState(T value) noexcept
{
    return (isFiniteValue(value) && value >= T(-100) && value <= T(100)) ? value : T(0);
}

template <typename T>
inline T softClip(T value, T ceiling) noexcept
{
    const T knee = T(0.75) * ceiling;
    const T a = std::abs(value);
    if (a <= knee)
        return value;
    const T shaped = knee + (ceiling - knee) * std::tanh((a - knee) / (ceiling - knee));
    return value < T(0) ? -shaped : shaped;
}

// Underflow to zero instead of slow denormals. ScopedNoDenormals in the
// processor covers the hosted path; this keeps the plain-C++ headless path
// identical without depending on the caller.
class DenormalGuard
{
public:
    DenormalGuard() noexcept
    {
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
        saved = _mm_getcsr();
        _mm_setcsr(saved | 0x8040u); // FTZ | DAZ
#endif
    }
    ~DenormalGuard() noexcept
    {
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
        _mm_setcsr(saved);
#endif
    }
    DenormalGuard(const DenormalGuard&) = delete;
    DenormalGuard& operator=(const DenormalGuard&) = delete;

private:
    unsigned int saved = 0u;
};

inline std::size_t nextPow2(std::size_t n) noexcept
{
    std::size_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

struct Params
{
    float volumeDb = 0.0f;
    float brightness = 0.5f; // 0..1
    float hammer = 0.5f;     // 0..1
    float sustainSec = 4.0f;
    float releaseSec = 0.4f;
    float reverbMix = 0.25f;  // 0..1 wet level; dry is always present (parallel)
    float reverbSize = 0.5f;  // 0..1
    float tuningCents = 0.0f;
};

inline Params sanitizeParams(const Params& in) noexcept
{
    Params p = in;
    p.volumeDb = std::clamp(finiteOr(p.volumeDb, 0.0f), -24.0f, 24.0f);
    p.brightness = std::clamp(finiteOr(p.brightness, 0.5f), 0.0f, 1.0f);
    p.hammer = std::clamp(finiteOr(p.hammer, 0.5f), 0.0f, 1.0f);
    p.sustainSec = std::clamp(finiteOr(p.sustainSec, 4.0f), 0.5f, 10.0f);
    p.releaseSec = std::clamp(finiteOr(p.releaseSec, 0.4f), 0.05f, 2.0f);
    p.reverbMix = std::clamp(finiteOr(p.reverbMix, 0.25f), 0.0f, 1.0f);
    p.reverbSize = std::clamp(finiteOr(p.reverbSize, 0.5f), 0.0f, 1.0f);
    p.tuningCents = std::clamp(finiteOr(p.tuningCents, 0.0f), -50.0f, 50.0f);
    return p;
}

// Feedback comb with the loop bounded by a soft-clipped product, a DC
// blocker, and a damping lowpass (DSP_RULES loop order).
struct CombFilter
{
    void prepare(std::size_t bufferSize, double delaySamples, double feedbackGain)
    {
        buffer.assign(bufferSize, 0.0);
        mask = bufferSize - 1; // bufferSize is a power of two
        write = 0;
        delay = delaySamples;
        feedback = feedbackGain;
        dampState = 0.0;
        dcPrevX = 0.0;
        dcPrevY = 0.0;
    }

    void setCoeffs(double dcR_, double dampCoeff_) noexcept
    {
        dcR = dcR_;
        dampCoeff = dampCoeff_;
    }

    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0);
        write = 0;
        dampState = 0.0;
        dcPrevX = 0.0;
        dcPrevY = 0.0;
    }

    void setDelay(double delaySamples) noexcept
    {
        delay = std::clamp(delaySamples, 1.0, static_cast<double>(buffer.size()) - 1.0);
    }

    double process(double x) noexcept
    {
        if (buffer.empty())
            return 0.0;
        const double y = readFractional();
        const double fb = softClip(feedback * y, 0.9);
        const double dc = fb - dcPrevX + dcR * dcPrevY;
        dcPrevX = fb;
        dcPrevY = boundedState(dc);
        dampState = boundedState(dampState + dampCoeff * (dc - dampState));
        buffer[write] = x + dampState;
        write = (write + 1) & mask;
        return y;
    }

private:
    double readFractional() const noexcept
    {
        const double pos = static_cast<double>(write) - delay;
        const double fl = std::floor(pos);
        const double frac = pos - fl;
        const std::size_t i0 = static_cast<std::size_t>(static_cast<long long>(fl)) & mask;
        const std::size_t i1 = (i0 + 1) & mask;
        return buffer[i0] * (1.0 - frac) + buffer[i1] * frac;
    }

    std::vector<double> buffer;
    std::size_t mask = 0;
    std::size_t write = 0;
    double delay = 1.0;
    double feedback = 0.7;
    double dampState = 0.0;
    double dcPrevX = 0.0;
    double dcPrevY = 0.0;
    double dcR = 0.998;
    double dampCoeff = 0.25;
};

struct AllpassFilter
{
    void prepare(std::size_t bufferSize, double delaySamples, double gain)
    {
        buffer.assign(bufferSize, 0.0);
        mask = bufferSize - 1;
        write = 0;
        delay = delaySamples;
        g = gain;
    }

    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0);
        write = 0;
    }

    void setDelay(double delaySamples) noexcept
    {
        delay = std::clamp(delaySamples, 1.0, static_cast<double>(buffer.size()) - 1.0);
    }

    double process(double x) noexcept
    {
        if (buffer.empty())
            return 0.0;
        const double y = -x + readFractional();
        buffer[write] = boundedState(x + g * y);
        write = (write + 1) & mask;
        return y;
    }

private:
    double readFractional() const noexcept
    {
        const double pos = static_cast<double>(write) - delay;
        const double fl = std::floor(pos);
        const double frac = pos - fl;
        const std::size_t i0 = static_cast<std::size_t>(static_cast<long long>(fl)) & mask;
        const std::size_t i1 = (i0 + 1) & mask;
        return buffer[i0] * (1.0 - frac) + buffer[i1] * frac;
    }

    std::vector<double> buffer;
    std::size_t mask = 0;
    std::size_t write = 0;
    double delay = 1.0;
    double g = 0.5;
};

struct SchroederReverb
{
    void prepare(double newSampleRate)
    {
        sampleRate = std::clamp(finiteOr(newSampleRate, 44100.0), 8000.0, 384000.0);
        const std::size_t combSize = nextPow2(static_cast<std::size_t>(sampleRate * 0.054) + 64);
        const std::size_t allSize = nextPow2(static_cast<std::size_t>(sampleRate * 0.0075) + 64);
        for (std::size_t ch = 0; ch < combs.size(); ++ch)
            for (std::size_t i = 0; i < combs[ch].size(); ++i)
                combs[ch][i].prepare(combSize, 1000.0, kCombFeedback);
        for (std::size_t ch = 0; ch < allpasses.size(); ++ch)
            for (std::size_t i = 0; i < allpasses[ch].size(); ++i)
                allpasses[ch][i].prepare(allSize, 200.0, 0.5);
        const double dcR = std::exp(-2.0 * kPi * 10.0 / sampleRate);
        const double dampCoeff = 1.0 - std::exp(-2.0 * kPi * 2000.0 / sampleRate);
        for (std::size_t ch = 0; ch < combs.size(); ++ch)
            for (std::size_t i = 0; i < combs[ch].size(); ++i)
                combs[ch][i].setCoeffs(dcR, dampCoeff);
        setSize(0.5);
    }

    void reset()
    {
        for (std::size_t ch = 0; ch < combs.size(); ++ch)
        {
            for (auto& c : combs[ch])
                c.reset();
            for (auto& a : allpasses[ch])
                a.reset();
        }
    }

    void setSize(double size01) noexcept
    {
        const double scale = 0.5 + std::clamp(finiteOr(size01, 0.5), 0.0, 1.0);
        for (std::size_t ch = 0; ch < combs.size(); ++ch)
            for (std::size_t i = 0; i < combs[ch].size(); ++i)
                combs[ch][i].setDelay(kCombMs[i] * 0.001 * sampleRate * scale);
        for (std::size_t ch = 0; ch < allpasses.size(); ++ch)
            for (std::size_t i = 0; i < allpasses[ch].size(); ++i)
                allpasses[ch][i].setDelay(kAllMs[i] * 0.001 * sampleRate * scale);
    }

    double process(int channel, double x) noexcept
    {
        if (channel < 0 || channel > 1)
            return 0.0;
        const auto index = static_cast<std::size_t>(channel);
        double y = 0.0;
        for (auto& c : combs[index])
            y += c.process(x);
        y *= 0.25;
        for (auto& a : allpasses[index])
            y = a.process(y);
        return boundedState(y);
    }

private:
    static constexpr std::array<double, 4> kCombMs {{ 29.7, 31.1, 33.9, 35.8 }};
    static constexpr std::array<double, 2> kAllMs {{ 5.0, 1.7 }};

    std::array<std::array<CombFilter, 4>, 2> combs;
    std::array<std::array<AllpassFilter, 2>, 2> allpasses;
    double sampleRate = 44100.0;
};

class Engine
{
public:
    static constexpr int kNumVoices = 16;
    static constexpr int kMaxPartials = 24;
    static constexpr int kTableSize = 4096;

    void prepare(double newSampleRate, int maxBlockSize, const Params& params)
    {
        sampleRate = std::clamp(finiteOr(newSampleRate, 44100.0), 8000.0, 384000.0);
        (void)maxBlockSize; // renders in place; no scratch buffers needed
        sineTable.resize(kTableSize);
        for (std::size_t i = 0; i < kTableSize; ++i)
            sineTable[i] = std::sin(2.0 * kPi * static_cast<double>(i) / static_cast<double>(kTableSize));
        const double nx = 2.0 * kPi * 2500.0 / sampleRate;
        noiseLPcoeff = nx / (1.0 + nx);
        smoothCoeff = 1.0 - std::exp(-1.0 / (0.02 * sampleRate));
        reverb.prepare(sampleRate);
        reverbDcR = std::exp(-2.0 * kPi * 10.0 / sampleRate);
        // Ring-out budget: enough for the comb bank to decay below audibility,
        // derived from the feedback gain and the longest comb delay.
        const double longestComb = 0.0358 * 1.5;
        const double t60 = longestComb * std::log(0.001) / std::log(kCombFeedback);
        reverbTailSamples = static_cast<long long>((t60 + 0.25) * sampleRate);
        reset(params);
    }

    void reset(const Params& params)
    {
        const Params p = sanitizeParams(params);
        for (auto& v : voices)
            v = Voice {};
        pedalDown = false;
        noiseState = 0x9E3779B97F4A7C15ull;
        masterLP_L = 0.0;
        masterLP_R = 0.0;
        reverbDcInL = 0.0;
        reverbDcInR = 0.0;
        reverbDcOutL = 0.0;
        reverbDcOutR = 0.0;
        reverbTail = 0;
        reverbDcR = std::exp(-2.0 * kPi * 10.0 / sampleRate);
        gainSmooth = std::pow(10.0, static_cast<double>(p.volumeDb) / 20.0);
        brightnessSmooth = static_cast<double>(p.brightness);
        reverbMixSmooth = static_cast<double>(p.reverbMix);
        reverb.reset();
        reverb.setSize(static_cast<double>(p.reverbSize));
    }

    void noteOn(int note, float velocity, const Params& params)
    {
        if (note < 0 || note > 127)
            return;
        const Params p = sanitizeParams(params);
        const double vel = std::clamp(finiteOr(velocity, 0.0f), 0.0f, 1.0f);
        if (vel <= 0.0)
        {
            noteOff(note, params);
            return;
        }

        Voice& v = findVoice(note);
        const double tuning = std::pow(2.0, static_cast<double>(p.tuningCents) / 1200.0);
        const double f0 = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0) * tuning;
        double B = 1.0e-4 * std::pow(261.63 / f0, 2.0);
        B = std::clamp(B, 1.0e-7, 0.01);
        const double nyquist = sampleRate * 0.45;
        const double alpha = 2.5 + (0.8 - 2.5) * static_cast<double>(p.brightness);
        const double velGain = std::pow(vel, 1.5) * 0.9;
        // Sustain is the decay time constant of the reference pitch (C4). Real
        // piano low strings ring longer and high strings shorter, but bounded:
        // a note never rings longer than kMaxNoteTauSeconds, whatever the pitch.
        const double tauScale = std::clamp(std::pow(261.63 / f0, 0.25), 0.5, 1.5);
        const double sustain = std::min(static_cast<double>(p.sustainSec) * tauScale,
                                        kMaxNoteTauSeconds);

        double normSq = 0.0;
        int count = 0;
        for (int k = 1; k <= kMaxPartials; ++k)
        {
            const double fk = static_cast<double>(k) * f0 * std::sqrt(1.0 + B * static_cast<double>(k * k));
            if (fk >= nyquist)
                break;
            const double raw = std::pow(static_cast<double>(k), -alpha);
            normSq += raw * raw;
            ++count;
        }
        if (count == 0)
            return; // fundamental above Nyquist: silent, do not occupy a voice
        const double norm = std::sqrt(normSq);
        const double invNorm = norm > 0.0 ? 1.0 / norm : 0.0;

        int n = 0;
        for (int k = 1; k <= kMaxPartials; ++k)
        {
            const double fk = static_cast<double>(k) * f0 * std::sqrt(1.0 + B * static_cast<double>(k * k));
            if (fk >= nyquist)
                break;
            const auto slot = static_cast<std::size_t>(n);
            v.phaseInc[slot] = fk / sampleRate;
            v.phase[slot] = hashPhase(note, k);
            v.amp[slot] = velGain * std::pow(static_cast<double>(k), -alpha) * invNorm;
            // sustain already carries the pitch scale (and the ceiling); each
            // higher partial decays faster than the one below it.
            const double tau = sustain / (1.0 + 0.7 * static_cast<double>(k - 1));
            v.decay[slot] = std::exp(-1.0 / (tau * sampleRate));
            ++n;
        }
        v.numPartials = static_cast<std::size_t>(n);
        v.note = note;
        v.active = true;
        v.releasing = false;
        v.pedaled = false;
        v.age = 0.0;
        v.releaseEnv = 1.0;
        const double pan = std::clamp((static_cast<double>(note) - 21.0) / 87.0, 0.0, 1.0);
        v.panL = std::cos(pan * kPi * 0.5);
        v.panR = std::sin(pan * kPi * 0.5);
        v.noiseAmp = static_cast<double>(p.hammer) * vel * 0.35;
        v.noiseCoeff = std::exp(-1.0 / (0.008 * sampleRate));
        v.noiseLP = 0.0;
    }

    void noteOff(int note, const Params& params)
    {
        const Params p = sanitizeParams(params);
        for (auto& v : voices)
        {
            if (v.active && v.note == note && !v.releasing)
            {
                if (pedalDown)
                    v.pedaled = true;
                else
                    startRelease(v, p);
            }
        }
    }

    void setPedal(bool down, const Params& params)
    {
        pedalDown = down;
        if (!down)
        {
            const Params p = sanitizeParams(params);
            for (auto& v : voices)
                if (v.active && v.pedaled && !v.releasing)
                    startRelease(v, p);
        }
    }

    // Ring-out the host should let run after the last note-off, computed to the
    // same -80 dBFS point the engine actually reaches: the slowest partial at
    // the lowest pitch, the damper envelope, and the reverb T60.
    double tailLengthSeconds(const Params& params) const noexcept
    {
        const Params p = sanitizeParams(params);
        const double kTauToMinus80dB = std::log(1.0 / kInaudibleAmp);
        const double lowestF0 = 440.0 * std::pow(2.0, (21.0 - 69.0) / 12.0);
        const double tauScale = std::clamp(std::pow(261.63 / lowestF0, 0.25), 0.5, 1.5);
        const double longestTau = std::min(static_cast<double>(p.sustainSec) * tauScale,
                                           kMaxNoteTauSeconds);
        const double damper = static_cast<double>(p.releaseSec);
        const double longestComb = 0.0358 * 1.5;
        const double t60 = longestComb * std::log(0.001) / std::log(kCombFeedback);
        return longestTau * kTauToMinus80dB + damper * kTauToMinus80dB + t60 + 0.25;
    }

    void allNotesOff(const Params& params)
    {
        const Params p = sanitizeParams(params);
        for (auto& v : voices)
            if (v.active && !v.releasing)
                startRelease(v, p);
    }

    template <typename Sample>
    void process(const Params& params, Sample* outL, Sample* outR, int numSamples)
    {
        if (numSamples <= 0 || outL == nullptr)
            return;
        const DenormalGuard denormalGuard;
        const bool stereo = (outR != nullptr);
        const Params p = sanitizeParams(params);
        const double gainTarget = std::pow(10.0, static_cast<double>(p.volumeDb) / 20.0);
        const double brightnessTarget = static_cast<double>(p.brightness);
        const double mixTarget = static_cast<double>(p.reverbMix);
        reverb.setSize(static_cast<double>(p.reverbSize));
        // The master tone is a one-pole: its coefficient only depends on the
        // (slowly smoothed) brightness, so recompute it once per sample only
        // while brightness is actually moving, otherwise once per block.
        double lpCoeff = masterLpCoefficient(brightnessSmooth);
        const bool brightnessMoving = std::abs(brightnessTarget - brightnessSmooth) > 1.0e-9;

        for (int i = 0; i < numSamples; ++i)
        {
            gainSmooth += smoothCoeff * (gainTarget - gainSmooth);
            brightnessSmooth += smoothCoeff * (brightnessTarget - brightnessSmooth);
            reverbMixSmooth += smoothCoeff * (mixTarget - reverbMixSmooth);

            double dryL = 0.0;
            double dryR = 0.0;
            bool anyVoice = false;
            for (auto& v : voices)
            {
                if (!v.active)
                    continue;
                anyVoice = true;
                v.age += 1.0;
                if (v.releasing)
                {
                    v.releaseEnv = boundedState(v.releaseEnv * v.releaseCoeff);
                    if (v.releaseEnv < 0.0005)
                    {
                        v.active = false;
                        v.note = -1;
                        continue;
                    }
                }

                double sum = 0.0;
                for (std::size_t k = 0; k < v.numPartials; ++k)
                {
                    double ph = v.phase[k] + v.phaseInc[k];
                    if (ph >= 1.0)
                        ph -= 1.0;
                    v.phase[k] = boundedState(ph);
                    const double a = boundedState(v.amp[k] * v.decay[k]);
                    v.amp[k] = a;
                    sum += a * sineLookup(v.phase[k]);
                }
                sum *= v.releaseEnv;

                if (! v.releasing && v.numPartials > 0 && v.amp[0] < kInaudibleAmp)
                {
                    // The note has decayed below audibility on its own: free the
                    // voice so the tail is finite and the idle output is silent.
                    v.active = false;
                    v.note = -1;
                    continue;
                }

                if (v.noiseAmp > 0.0005)
                {
                    const double n = nextNoise();
                    v.noiseLP += noiseLPcoeff * (n - v.noiseLP);
                    sum += v.noiseAmp * v.noiseLP;
                    v.noiseAmp *= v.noiseCoeff;
                }

                if (stereo)
                {
                    dryL += sum * v.panL;
                    dryR += sum * v.panR;
                }
                else
                {
                    dryL += sum;
                }
            }

            if (brightnessMoving)
                lpCoeff = masterLpCoefficient(brightnessSmooth);
            masterLP_L += lpCoeff * (dryL - masterLP_L);
            masterLP_R += lpCoeff * (dryR - masterLP_R);
            if (! anyVoice)
            {
                // No voice left: flush the one-pole tail (it decays slowly into
                // denormals) and stop feeding the reverb, so an idle engine
                // settles to exact digital silence instead of a subnormal floor.
                masterLP_L = 0.0;
                masterLP_R = 0.0;
            }

            double wetL = 0.0;
            double wetR = 0.0;
            if (reverbMixSmooth > 0.0001 && (anyVoice || reverbTail > 0))
            {
                const double mono = 0.5 * (masterLP_L + masterLP_R);
                wetL = reverb.process(0, mono);
                wetR = reverb.process(1, mono);
                // The hammer burst injects DC into the combs; strip it on the return.
                const double dcL = wetL - reverbDcInL + reverbDcR * reverbDcOutL;
                reverbDcInL = wetL;
                reverbDcOutL = boundedState(dcL);
                const double dcRval = wetR - reverbDcInR + reverbDcR * reverbDcOutR;
                reverbDcInR = wetR;
                reverbDcOutR = boundedState(dcRval);
                wetL = reverbDcOutL;
                wetR = reverbDcOutR;
                if (anyVoice)
                    reverbTail = reverbTailSamples;
            }
            else
            {
                wetL = 0.0;
                wetR = 0.0;
            }

            if (! anyVoice && reverbTail > 0)
                --reverbTail;

            const double outLval = (masterLP_L + wetL * reverbMixSmooth) * gainSmooth;
            const double outRval = (masterLP_R + wetR * reverbMixSmooth) * gainSmooth;
            // Hard safety ceiling (AGENTS.md §7): never reach the bus above +6 dBFS.
            outL[i] += static_cast<Sample>(std::clamp(finiteOr(outLval, 0.0), -2.0, 2.0));
            if (stereo)
                outR[i] += static_cast<Sample>(std::clamp(finiteOr(outRval, 0.0), -2.0, 2.0));

            if (! anyVoice && reverbTail == 0)
            {
                // Reverb has finished ringing: drop the residual return-blocker
                // state so the idle output is bit-exact zero.
                reverbDcInL = 0.0;
                reverbDcInR = 0.0;
                reverbDcOutL = 0.0;
                reverbDcOutR = 0.0;
                reverb.reset();
            }
        }
    }

private:
    struct Voice
    {
        bool active = false;
        bool releasing = false;
        bool pedaled = false;
        int note = -1;
        double age = 0.0;
        double panL = 1.0;
        double panR = 0.0;
        double releaseEnv = 1.0;
        double releaseCoeff = 1.0;
        double noiseAmp = 0.0;
        double noiseCoeff = 1.0;
        double noiseLP = 0.0;
        std::size_t numPartials = 0;
        std::array<double, kMaxPartials> phase {};
        std::array<double, kMaxPartials> phaseInc {};
        std::array<double, kMaxPartials> amp {};
        std::array<double, kMaxPartials> decay {};
    };

    double masterLpCoefficient(double brightness) const noexcept
    {
        const double cutoff = 2000.0 * std::pow(9.0, brightness);
        const double x = 2.0 * kPi * cutoff / sampleRate;
        return x / (1.0 + x); // always below Nyquist by construction
    }

    double sineLookup(double phase) const noexcept
    {
        const double idx = phase * static_cast<double>(kTableSize);
        const int i0 = static_cast<int>(idx);
        const double frac = idx - static_cast<double>(i0);
        const double a = sineTable[static_cast<std::size_t>(i0)];
        const double b = sineTable[static_cast<std::size_t>((i0 + 1) & (kTableSize - 1))];
        return a + (b - a) * frac;
    }

    double nextNoise() noexcept
    {
        std::uint64_t x = noiseState;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        noiseState = x;
        const std::uint64_t y = x * 0x2545F4914F6CDD1Dull;
        const double u = static_cast<double>(y >> 11) * (1.0 / 9007199254740992.0);
        return u * 2.0 - 1.0;
    }

    static double hashPhase(int note, int k) noexcept
    {
        const double h = std::sin(static_cast<double>(note) * 12.9898 + static_cast<double>(k) * 78.233) * 43758.5453;
        return h - std::floor(h);
    }

    Voice& findVoice(int note) noexcept
    {
        for (auto& v : voices)
            if (v.active && v.note == note)
                return v;
        for (auto& v : voices)
            if (!v.active)
                return v;
        Voice* candidate = nullptr;
        double bestEnv = 1.0e9;
        for (auto& v : voices)
        {
            if (v.active && v.releasing && v.releaseEnv < bestEnv)
            {
                bestEnv = v.releaseEnv;
                candidate = &v;
            }
        }
        if (candidate != nullptr)
            return *candidate;
        double bestAge = -1.0;
        for (auto& v : voices)
        {
            if (v.active && v.age > bestAge)
            {
                bestAge = v.age;
                candidate = &v;
            }
        }
        return *candidate;
    }

    void startRelease(Voice& v, const Params& p) noexcept
    {
        v.releasing = true;
        v.pedaled = false;
        const double rel = static_cast<double>(p.releaseSec);
        v.releaseCoeff = std::exp(-1.0 / (rel * sampleRate));
    }

    double sampleRate = 44100.0;
    std::vector<double> sineTable;
    std::array<Voice, kNumVoices> voices;
    bool pedalDown = false;
    std::uint64_t noiseState = 0x9E3779B97F4A7C15ull;
    double masterLP_L = 0.0;
    double masterLP_R = 0.0;
    double reverbDcInL = 0.0;
    double reverbDcInR = 0.0;
    double reverbDcOutL = 0.0;
    double reverbDcOutR = 0.0;
    double reverbDcR = 0.998;
    long long reverbTail = 0;
    long long reverbTailSamples = 88200;
    double gainSmooth = 1.0;
    double brightnessSmooth = 0.5;
    double reverbMixSmooth = 0.25;
    double smoothCoeff = 0.001;
    double noiseLPcoeff = 0.1;
    SchroederReverb reverb;
};

} // namespace piano
