#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

namespace echo_echo
{

// §7 NaN and Inf have every exponent bit set. Unlike std::isfinite, this test
// §7 survives the /fp:fast used by Release builds.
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

inline constexpr std::array<double, 11> kDivisionFractions {{
    1.0 / 128.0, 1.0 / 64.0, 1.0 / 48.0, 1.0 / 32.0, 1.0 / 24.0, 1.0 / 16.0,
    1.0 / 12.0, 1.0 / 8.0, 1.0 / 6.0, 1.0 / 4.0, 1.0 / 2.0 }};

inline constexpr std::array<const char*, 11> kDivisionLabels {{
    "1/128", "1/64", "1/32T", "1/32", "1/16T", "1/16",
    "1/8T", "1/8", "1/4T", "1/4", "1/2" }};

inline constexpr double kMinimumSyncBpm = 20.0;

inline double divisionSeconds(int index, double bpm) noexcept
{
    const int i = std::clamp(index, 0, 10);
    const double safeBpm = (bpm >= kMinimumSyncBpm && bpm <= 400.0) ? bpm : 120.0;
    return kDivisionFractions[static_cast<std::size_t>(i)] * 240.0 / safeBpm;
}

inline int normalizedToDivision(float normalised) noexcept
{
    const double n = std::clamp(static_cast<double>(finiteOr(normalised, 0.0f)), 0.0, 1.0);
    return std::clamp(static_cast<int>(std::lround(n * 10.0)), 0, 10);
}

enum class Mode : int { Normal = 0, Triggered = 1, Roll = 2 };
enum class DriveType : int { Limiter = 0, Overdrive = 1, Distortion = 2, Tube = 3 };

struct Params
{
    int mode = 0;                     
    bool trig = false;                
    float roll = 0.0f;                
    double timeMs = 250.0;           
    double offsetMs = 0.0;            
    bool keepPitch = true;            
    bool pingPong = false;            
    float pan = 0.0f;                
    float feedback = 0.5f;            
    float feedbackOffsetR = 0.0f;     
    bool diffusionOn = false;         
    float diffusionSpread = 0.5f;     
    float diffusionAmount = 0.5f;    
    float drive = 0.0f;               
    int driveType = 0;               
    float filterFreqHz = 2000.0f;     
    float filterReso = 0.0f;          
    float env = 0.0f;                 
    float wobble = 0.0f;             
    float lfoRateHz = 1.0f;          
    float lfoAmount = 0.0f;          
    float dryWet = 0.5f;             
    float ducking = 0.0f;            
};

template <typename Sample>
class Engine final
{
public:
    Engine()
    {
        // §7 The oscillators evaluate f(phase - pi), so these yield sin and cos of the phase.
        lfo[0].initialise([](double x) { return -std::sin(x); }, 1024);
        lfo[1].initialise([](double x) { return -std::cos(x); }, 1024);

        // §7 JUCE ballistics times are 2*pi time constants.
        envelope.setAttackTime(twoPi * 3.0);
        envelope.setReleaseTime(twoPi * 150.0);
        duckEnvelope.setAttackTime(twoPi * 4.0);
        duckEnvelope.setReleaseTime(twoPi * 250.0);
    }

    void prepare(double newSampleRate, int maxBlockSize, const Params& params)
    {
        sampleRate = std::clamp(finiteOr(newSampleRate, 44100.0), 8000.0, 384000.0);

        const auto blockSize = static_cast<juce::uint32>(std::max(1, maxBlockSize));
        const juce::dsp::ProcessSpec mono { sampleRate, blockSize, 1 };
        const juce::dsp::ProcessSpec stereo { sampleRate, blockSize, 2 };

        constexpr double maxSyncedDelaySeconds =
            2.0 * kDivisionFractions.back() * 240.0 / kMinimumSyncBpm + 0.1;
        delay.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate * maxSyncedDelaySeconds)) + 64);
        delay.prepare(stereo);
        maxDelay = static_cast<double>(delay.getMaximumDelayInSamples() - 8);

        for (auto& stage : diffusers)
        {
            stage.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate * 0.05)) + 8);
            stage.prepare(stereo);
        }

        // §7 8 times at 44.1 and 48 kHz, less at higher rates, which leave more room above the audible range.
        // §7 The first stage decides what folds back just below Nyquist, and a lowpass after it keeps that out
        // §7 of the feedback. Below 50 kHz that is close to the audible range, so there the stage is steeper
        // §7 and the lowpass sits higher.
        using Oversampling = juce::dsp::Oversampling<double>;
        const bool lowRate = sampleRate < 50000.0;
        const float firstWidth = lowRate ? 0.02f : 0.15f;
        const int stages = lowRate ? 3 : (sampleRate < 100000.0 ? 2 : 1);
        oversampler.clearOversamplingStages();
        for (int i = 0; i < stages; ++i)
            oversampler.addOversamplingStage(Oversampling::filterHalfBandPolyphaseIIR,
                                             i == 0 ? firstWidth : 0.10f, -90.0f, i == 0 ? firstWidth : 0.12f, -90.0f + 10.0f * static_cast<float>(i));
        oversampler.setUsingIntegerLatency(true);
        oversampler.initProcessing(kChunk);
        loopLowpass.prepare({ sampleRate, blockSize, 4 });
        loopLowpass.setCutoffFrequency(lowRate ? sampleRate * 0.45 : sampleRate * 0.40);
        // §7 The steep stage and the lowpass delay 1 kHz by about 0.2 and 12 kHz by about 2 samples more than
        // §7 getLatencyInSamples() reports. One whole sample covers that without an interpolated read.
        colorLatency = oversampler.getLatencyInSamples() + (lowRate ? 1.0 : 0.0);
        colorFilter.prepare(sampleRate * static_cast<double>(oversampler.getOversamplingFactor()));
        envelope.prepare(mono);
        duckEnvelope.prepare(mono);
        for (auto& oscillator : lfo)
            oscillator.prepare(mono);

        // §7 Two cascaded lowpass stages for the wobble noise (one per filter channel).
        wobbleFilter.prepare(stereo);
        wobbleFilter.setCutoffFrequency(std::min(kWobbleHz, sampleRate * 0.45));
        // §7 White noise through this lowpass gets quieter as the sample rate rises. This gain cancels
        // §7 that and gives the delay modulation an RMS of kWobbleSeconds at 100 % Wobble.
        wobbleScale = kWobbleSeconds * sampleRate
            * std::sqrt(6.0 * sampleRate / (juce::MathConstants<double>::pi * kWobbleHz));

        const auto prepareSmoother = [this, &mono](auto& filter, double tauSeconds)
        {
            filter.prepare(mono);
            filter.setCutoffFrequency(std::min(1.0 / (twoPi * tauSeconds), sampleRate * 0.45));
        };
        prepareSmoother(rollLate, 0.250);
        prepareSmoother(rollMix, 0.030);
        prepareSmoother(duckGain, 0.040);
        for (auto& glide : glides)
            prepareSmoother(glide, 0.060);
        splice.reset(sampleRate, kSpliceSeconds);
        // §7 The splice search reads the history at 96 kHz or less, so its cost stays bounded at higher rates.
        matchStep = std::max(1, static_cast<int>(sampleRate / 48000.0));
        const auto matchLength = static_cast<std::size_t>(0.015 * sampleRate / matchStep);
        const auto matchRange = static_cast<std::size_t>(0.005 * sampleRate / matchStep);
        for (std::size_t i = 0; i < matchOld.size(); ++i)
        {
            matchOld[i].assign(matchLength, 0.0f);
            matchNew[i].assign(matchLength + 2 * matchRange, 0.0f);
        }

        for (auto* value : { &timeMs, &offsetMs, &env, &wobble, &lfoAmount, &spread, &reso })
            value->reset(sampleRate, 0.05);
        for (auto* value : { &feedback, &feedbackOffset, &pan, &bounce, &pingPong, &drive, &dryWet, &diffusionAmount })
            value->reset(sampleRate, 0.05);
        cutoffHz.reset(sampleRate, 0.05);
        gate.reset(sampleRate, 0.010);
        tail.reset(sampleRate, 0.010);
        typeFade.reset(sampleRate, 0.010);

        reset(params);
    }

    // §7 Clears all audio history and snaps every smoother to the given parameters.
    void reset(const Params& params)
    {
        if (maxDelay <= 0.0) // §7 hosts may reset before the first prepare(), when the delay lines have no channels
            return;

        const Params p = sanitizeParams(params);

        clearHistory();
        tail.setCurrentAndTargetValue(Sample(1));
        driveType = previousType = p.driveType;
        typeFade.setCurrentAndTargetValue(Sample(1));
        envelope.reset();
        duckEnvelope.reset();
        wobbleFilter.reset();
        noise.setSeed(0x5EC0FFEE);

        applyParams(p, true);
        for (auto& oscillator : lfo)
            oscillator.reset();

        rollLate.reset(0.0);
        rollMix.reset(rollMixTarget(p, 0.0));
        gate.setCurrentAndTargetValue(gateTarget(p, 0.0));
        duckGain.reset(1.0);

        resetHeads({ delaySamples(p.timeMs), delaySamples(p.timeMs + p.offsetMs) });
        updateColorFilter(cutoffHz.getCurrentValue(), reso.getCurrentValue());
        updateDiffusion(spread.getCurrentValue(), false);
        wasDiffusing = false;
    }

    // §7 After a state load: fades the old echoes out, then clears them. Audio-thread safe.
    void clearTail(const Params& params)
    {
        if (recorded <= kInitialRecorded)
            reset(params);
        else
            tail.setTargetValue(Sample(0));
    }

    void process(const Params& params, const Sample* inL, const Sample* inR,
                 Sample* outL, Sample* outR, int numSamples)
    {
        if (numSamples <= 0 || maxDelay <= 0.0 || inL == nullptr || inR == nullptr
            || outL == nullptr || outR == nullptr)
            return;

        const Params p = sanitizeParams(params);
        applyParams(p, false);

        const bool diffusing = p.diffusionOn || diffusionAmount.isSmoothing();
        if (diffusing && ! wasDiffusing)
            for (auto& stage : diffusers)
                stage.reset();
        wasDiffusing = diffusing;

        if (p.driveType != driveType && ! typeFade.isSmoothing())
        {
            previousType = std::exchange(driveType, p.driveType);
            typeFade.setCurrentAndTargetValue(Sample(0));
            typeFade.setTargetValue(Sample(1));
            previousShapers = std::exchange(shapers, {});
        }

        // §7 The feedback of a chunk is written after the whole chunk was read, so no read may reach into
        // §7 it. Modulation takes up to 45 % off the delay, and a splice offset up to 25 % before that.
        const double shortestTarget = delaySamples(std::min(timeMs.getCurrentValue(), p.timeMs));
        for (int start = 0; start < numSamples;)
        {
            const double shortest = std::min({ shortestTarget, heads[0], heads[1], spliceFrom[0], spliceFrom[1] });
            const int safeLength = static_cast<int>(0.55 * 0.75 * shortest - colorLatency) - 2;
            const int count = std::min(numSamples - start, std::clamp(safeLength, 1, kChunk));
            processChunk(p, diffusing, inL + start, inR + start, outL + start, outR + start, count);
            start += count;
        }
    }

private:
    void processChunk(const Params& p, bool diffusing, const Sample* inL, const Sample* inR,
                      Sample* outL, Sample* outR, int count)
    {
        std::array<double, kChunk> level;
        for (int n = 0; n < count; ++n)
        {
            const auto i = static_cast<std::size_t>(n);

            // §7 ---- delay-time modulation ----
            level[i] = static_cast<double>(std::max(std::abs(finiteOr(inL[n], Sample(0))),
                                                    std::abs(finiteOr(inR[n], Sample(0)))));
            const double wobbleNow = guardedStep(
                wobbleFilter, 1, guardedStep(wobbleFilter, 0, noise.nextDouble() * 2.0 - 1.0));
            const double sharedMod = sampleRate * 0.010 * env.getNextValue() * guardedStep(envelope, 0, level[i])
                                   + wobbleScale * wobble.getNextValue() * wobbleNow;
            const double lfoDepth = sampleRate * 0.004 * lfoAmount.getNextValue();
            const double modL = sharedMod + lfoDepth * lfo[0].processSample(0.0);
            const double modR = sharedMod + lfoDepth * lfo[1].processSample(0.0);

            const double timeNow = timeMs.getNextValue();
            advanceHeads(p.keepPitch, { delaySamples(timeNow), delaySamples(timeNow + offsetMs.getNextValue()) });

            // §7 ---- delay read and diffusion ----
            Sample echoL = readDelay(0, modL);
            Sample echoR = readDelay(1, modR);
            recorded += 1.0;
            if (spread.isSmoothing())
            {
                const double spreadNow = spread.getNextValue();
                updateDiffusion(spreadNow, spread.isSmoothing());
            }
            if (diffusing)
            {
                const Sample amount = diffusionAmount.getNextValue();
                echoL = diffuse(0, echoL, amount);
                echoR = diffuse(1, echoR, amount);
            }
            color[0][i] = static_cast<double>(echoL);
            color[1][i] = static_cast<double>(echoR);
        }

        processColor(count);

        for (int n = 0; n < count; ++n)
        {
            const auto i = static_cast<std::size_t>(n);
            const Sample xL = finiteOr(inL[n], Sample(0));
            const Sample xR = finiteOr(inR[n], Sample(0));
            const Sample colorL = static_cast<Sample>(color[0][i]);
            const Sample colorR = static_cast<Sample>(color[1][i]);

            // §7 ---- roll / trigger gating ----
            const double late = guardedStep(rollLate, 0, static_cast<double>(p.roll));
            gate.setTargetValue(gateTarget(p, late));
            const Sample gateNow = gate.getNextValue();
            const Sample rollMixNow = static_cast<Sample>(guardedStep(rollMix, 0, rollMixTarget(p, late)));

            // §7 ---- input injection and delay write ----
            const Sample cross = crossNow[i];
            const Sample panNow = pan.getNextValue();
            const Sample bounceNow = bounce.getNextValue();
            const Sample monoIn = (xL + xR) * Sample(0.5);
            const Sample injL = xL + cross * (monoIn * (Sample(1) - bounceNow) * Sample(0.5) - xL);
            const Sample injR = xR + cross * (monoIn * (Sample(1) + bounceNow) * Sample(0.5) - xR);
            delay.pushSample(0, boundedState(injL * gateNow + static_cast<Sample>(color[2][i])));
            delay.pushSample(1, boundedState(injR * gateNow + static_cast<Sample>(color[3][i])));

            // §7 ---- output ----
            const double duckTarget = 1.0 - static_cast<double>(p.ducking)
                * std::min(1.0, 2.0 * guardedStep(duckEnvelope, 0, level[i]));
            const Sample duckNow = static_cast<Sample>(guardedStep(duckGain, 0, duckTarget));

            const Sample wetL = (Sample(1) - rollMixNow) * xL + rollMixNow * colorL;
            const Sample wetR = (Sample(1) - rollMixNow) * xR + rollMixNow * colorR;
            const Sample balanceL = Sample(1) - (Sample(1) - cross) * std::max(panNow, Sample(0));
            const Sample balanceR = Sample(1) + (Sample(1) - cross) * std::min(panNow, Sample(0));

            const Sample dw = dryWet.getNextValue();
            outL[n] = xL * (Sample(1) - dw) + wetL * balanceL * duckNow * dw;
            outR[n] = xR * (Sample(1) - dw) + wetR * balanceR * duckNow * dw;
        }

        if (tail.getCurrentValue() <= Sample(0))
        {
            clearHistory();
            tail.setCurrentAndTargetValue(Sample(1));
        }
    }

    static constexpr double twoPi = juce::MathConstants<double>::twoPi;
    static constexpr double kMinResonance = 0.7071067811865476;
    static constexpr double kMaxResonance = 8.0;
    static constexpr double kInitialRecorded = 2.0;

    static constexpr int kChunk = 32;
    static constexpr double kWobbleHz = 2.5;
    static constexpr double kWobbleSeconds = 0.0005;
    static constexpr double kSpliceSeconds = 0.025;
    static constexpr int kCoarse = 4; // §7 the splice search tries every 4th offset, then those next to the best

    void resetHeads(const std::array<double, 2>& target)
    {
        heads = spliceFrom = target;
        slip = 0.0;
        splice.setCurrentAndTargetValue(1.0);
        for (std::size_t i = 0; i < glides.size(); ++i)
            glides[i].reset(target[i]);
    }

    // §7 Moves both read heads towards their target. With Keep Pitch the heads splice to the new time,
    // §7 otherwise they glide there.
    void advanceHeads(bool keepPitch, const std::array<double, 2>& target)
    {
        if (splice.isSmoothing())
        {
            splice.getNextValue();
            return;
        }

        if (! keepPitch)
        {
            for (std::size_t i = 0; i < heads.size(); ++i)
                heads[i] = glides[i].processSample(0, target[i]);
            slip = 0.0;
            if (! (isFiniteValue(heads[0]) && isFiniteValue(heads[1])))
                resetHeads(target);
            return;
        }

        if (std::abs(target[0] + slip - heads[0]) > 0.5 || std::abs(target[1] + slip - heads[1]) > 0.5)
        {
            spliceFrom = heads;
            slip = findSplicePoint(target);
            splice.setCurrentAndTargetValue(0.0);
            splice.setTargetValue(1.0);
        }
        else
        {
            // §7 Return from the splice point to the exact time, at 0.2 % (3.5 cents) speed change.
            slip -= std::clamp(slip, -0.002, 0.002);
        }
        for (std::size_t i = 0; i < heads.size(); ++i)
        {
            heads[i] = target[i] + slip;
            glides[i].reset(heads[i]);
        }
    }

    // §7 Looks up to 5 ms around the target for the offset where the new audio lines up best with the
    // §7 old audio, so that the two do not cancel during the crossfade. One offset serves both
    // §7 channels, which keeps the stereo image. Also stores how similar the two signals are.
    // §7 Lengths and offsets in here count steps of matchStep samples.
    double findSplicePoint(const std::array<double, 2>& target)
    {
        const int length = static_cast<int>(matchOld[0].size());
        const int range = std::min(static_cast<int>(matchNew[0].size() - matchOld[0].size()) / 2,
                                   static_cast<int>(0.25 * std::min(target[0], target[1]) / matchStep));
        for (std::size_t i = 0; i < heads.size(); ++i)
        {
            // §7 The samples the heads are about to play, or the latest ones if those do not exist yet.
            constexpr double newest = kChunk + 2.0;
            const double firstNew = target[i] - static_cast<double>(range * matchStep);
            const double ahead = std::min({ static_cast<double>(length * matchStep), spliceFrom[i] - newest, firstNew - newest });
            const auto channel = static_cast<int>(i);
            for (int k = 0; k < length; ++k)
                matchOld[i][static_cast<std::size_t>(k)] = static_cast<float>(
                    readHistory(channel, spliceFrom[i] - ahead + static_cast<double>(k * matchStep)));
            for (int k = 0; k < length + 2 * range; ++k)
                matchNew[i][static_cast<std::size_t>(k)] = static_cast<float>(
                    readHistory(channel, firstNew - ahead + static_cast<double>(k * matchStep)));
        }

        const auto similarityAt = [this, length, range](int offset)
        {
            float product = 0.0f, energyOld = 0.0f, energyNew = 0.0f;
            for (std::size_t i = 0; i < heads.size(); ++i)
            {
                const float* a = matchOld[i].data();
                const float* b = matchNew[i].data() + range + offset;
                for (int k = 0; k < length; k += kCoarse)
                {
                    product += a[k] * b[k];
                    energyOld += a[k] * a[k];
                    energyNew += b[k] * b[k];
                }
            }
            return static_cast<double>(product) / std::sqrt(static_cast<double>(energyOld) * static_cast<double>(energyNew) + 1.0e-20);
        };

        int best = 0;
        double bestSimilarity = similarityAt(0);
        const auto consider = [&](int offset)
        {
            if (std::abs(offset) > range)
                return;
            const double candidate = similarityAt(offset);
            if (candidate > bestSimilarity + 0.001)
            {
                best = offset;
                bestSimilarity = candidate;
            }
        };
        for (int offset = kCoarse; offset <= range; offset += kCoarse)
        {
            consider(offset);
            consider(-offset);
        }
        const int coarse = best;
        for (int step = 1; step < kCoarse; ++step)
        {
            consider(coarse + step);
            consider(coarse - step);
        }
        spliceSimilarity = std::clamp(bestSimilarity, 0.0, 1.0);
        return static_cast<double>(best * matchStep);
    }

    // §7 A tanh curve with antiderivative anti-aliasing: the exact average of the curve between two inputs.
    // §7 The path from the last input to this one is taken in two halves. Weighting them 1:2:1 with the
    // §7 half before removes more aliasing than one average over the whole step.
    // §7 negativeCeiling below 1 clips the negative half of the wave earlier, which adds even harmonics.
    // §7 The curve is steepest at zero, where its gain is 1.
    struct TanhShaper
    {
        double process(double x, double negativeCeiling) noexcept
        {
            const double before = lastHalf;
            const double first = average(0.5 * (lastX + x), negativeCeiling);
            lastHalf = average(x, negativeCeiling);
            return 0.25 * before + 0.5 * first + 0.25 * lastHalf;
        }

    private:
        double average(double x, double negativeCeiling) noexcept
        {
            const double nextArea = area(x, negativeCeiling);
            const double step = x - lastX;
            const double middle = 0.5 * (x + lastX);
            const double ceiling = middle < 0.0 ? negativeCeiling : 1.0;
            const double y = std::abs(step) > 1.0e-5
                ? (nextArea - lastArea) / step
                : ceiling * std::tanh(middle / ceiling);
            lastX = x;
            lastArea = nextArea;
            return y;
        }

        // §7 Integral of ceiling * tanh(x / ceiling), written so that it cannot overflow.
        static double area(double x, double negativeCeiling) noexcept
        {
            const double ceiling = x < 0.0 ? negativeCeiling : 1.0;
            const double a = std::abs(x) / ceiling;
            return ceiling * ceiling * (a + std::log(1.0 + std::exp(-2.0 * a)) - 0.693147180559945309417);
        }

        double lastX = 0.0, lastArea = 0.0, lastHalf = 0.0;
    };

    // §7 State-variable bandpass with the same TPT structure as juce::dsp::StateVariableTPTFilter, which
    // §7 has no place for a soft-clipper inside its resonance loop.
    struct ResonantBandpass
    {
        void prepare(double newSampleRate)
        {
            sampleRate = newSampleRate;
            reset();
        }

        void reset() { states = {}; }

        void setCutoffFrequency(double hz)
        {
            g = std::tan(juce::MathConstants<double>::pi * hz / sampleRate);
            update();
        }

        void setQ(double newQ)
        {
            q = newQ;
            update();
        }

        double processSample(int channel, double x)
        {
            auto& [s1, s2] = states[static_cast<std::size_t>(channel)];
            const double high = h * (x - s1 * (g + damping) - s2);
            const double band = g * high + s1;
            const double low = g * band + s2;
            // §7 Feedback soft-clipper of the resonance loop (AGENTS.md section 7). It limits both filter states,
            // §7 so the resonance cannot build up without end. update() sets where it starts.
            s1 = boundedState(softClip(g * high + band, ceiling));
            s2 = boundedState(softClip(g * band + low, ceiling));
            return damping * band; // §7 unity gain at the centre frequency
        }

    private:
        void update()
        {
            damping = 1.0 / q;
            h = 1.0 / (1.0 + damping * g + g * g);
            // §7 A 0 dB sine drives the states up to Q * sqrt(1 + g^2); that is where saturation starts.
            ceiling = (4.0 / 3.0) * std::max(1.0, q) * std::sqrt(1.0 + g * g);
        }

        double sampleRate = 44100.0;
        double g = 0.0, q = 1.0, damping = 1.0, h = 1.0, ceiling = 1.0;
        std::array<std::array<double, 2>, 2> states {};
    };

    static float bounded(float v, float low, float high, float fallback) noexcept
    {
        return std::clamp(finiteOr(v, fallback), low, high);
    }

    static Params sanitizeParams(const Params& in) noexcept
    {
        Params p = in;
        p.mode = std::clamp(p.mode, 0, 2);
        p.driveType = std::clamp(p.driveType, 0, 3);
        p.timeMs = std::clamp(finiteOr(p.timeMs, 250.0), 1.0, 6000.0);
        p.offsetMs = std::clamp(finiteOr(p.offsetMs, 0.0), 0.0, 6000.0);
        p.roll = bounded(p.roll, 0.0f, 1.0f, 0.0f);
        p.pan = bounded(p.pan, -1.0f, 1.0f, 0.0f);
        p.feedback = bounded(p.feedback, 0.0f, 2.0f, 0.5f);
        p.feedbackOffsetR = bounded(p.feedbackOffsetR, -1.0f, 1.0f, 0.0f);
        p.diffusionSpread = bounded(p.diffusionSpread, 0.0f, 1.0f, 0.5f);
        p.diffusionAmount = bounded(p.diffusionAmount, 0.0f, 1.0f, 0.5f);
        p.drive = bounded(p.drive, 0.0f, 1.0f, 0.0f);
        p.filterFreqHz = bounded(p.filterFreqHz, 20.0f, 20000.0f, 2000.0f);
        p.filterReso = bounded(p.filterReso, 0.0f, 1.0f, 0.0f);
        p.env = bounded(p.env, -1.0f, 1.0f, 0.0f);
        p.wobble = bounded(p.wobble, 0.0f, 1.0f, 0.0f);
        p.lfoRateHz = bounded(p.lfoRateHz, 0.02f, 20.0f, 1.0f);
        p.lfoAmount = bounded(p.lfoAmount, 0.0f, 1.0f, 0.0f);
        p.dryWet = bounded(p.dryWet, 0.0f, 1.0f, 0.5f);
        p.ducking = bounded(p.ducking, 0.0f, 1.0f, 0.0f);
        return p;
    }

    void applyParams(const Params& p, bool snap)
    {
        const bool rollMode = p.mode == static_cast<int>(Mode::Roll);
        const auto setOrSnap = [](auto& smoother, auto target, bool snapNow)
        {
            if (snapNow)
                smoother.setCurrentAndTargetValue(target);
            else
                smoother.setTargetValue(target);
        };
        const auto set = [snap, &setOrSnap](auto& smoother, auto target) { setOrSnap(smoother, target, snap); };

        // §7 Keep Pitch crossfades straight to the new time; only the glide needs a ramped target.
        setOrSnap(timeMs, p.timeMs, snap || p.keepPitch);
        setOrSnap(offsetMs, p.offsetMs, snap || p.keepPitch);

        set(env, static_cast<double>(p.env));
        set(wobble, static_cast<double>(p.wobble));
        set(lfoAmount, static_cast<double>(p.lfoAmount));
        set(spread, static_cast<double>(p.diffusionSpread));
        set(reso, static_cast<double>(p.filterReso));
        set(cutoffHz, static_cast<double>(p.filterFreqHz));

        set(feedback, static_cast<Sample>(rollMode ? std::max(p.feedback, p.roll) : p.feedback));
        set(feedbackOffset, static_cast<Sample>(p.feedbackOffsetR));
        set(pan, static_cast<Sample>(p.pan));
        // §7 Ping-Pong start side: -1 is hard left, +1 hard right. C starts left at half width, because a
        // §7 start in the middle would give both sides the same echo.
        const float width = 0.5f + 0.5f * std::abs(p.pan);
        set(bounce, static_cast<Sample>(p.pan > 0.0f ? width : -width));
        set(pingPong, p.pingPong ? Sample(1) : Sample(0));
        set(drive, static_cast<Sample>(p.drive));
        set(dryWet, static_cast<Sample>(p.dryWet));
        set(diffusionAmount, p.diffusionOn ? static_cast<Sample>(p.diffusionAmount) : Sample(0));

        for (auto& oscillator : lfo)
            oscillator.setFrequency(static_cast<double>(p.lfoRateHz), snap);

        // §7 The roll loop engages after roughly one echo repeat.
        const double rollTau = std::clamp(p.timeMs, 40.0, 2000.0) * 0.001;
        rollLate.setCutoffFrequency(std::min(1.0 / (twoPi * rollTau), sampleRate * 0.45));
    }

    static Sample gateTarget(const Params& p, double late) noexcept
    {
        if (p.mode == static_cast<int>(Mode::Triggered))
            return p.trig ? Sample(1) : Sample(0);
        if (p.mode == static_cast<int>(Mode::Roll))
            return late < 0.63 ? Sample(1) : Sample(0);
        return Sample(1);
    }

    static double rollMixTarget(const Params& p, double late) noexcept
    {
        return p.mode == static_cast<int>(Mode::Roll) ? std::clamp((late - 0.35) / 0.65, 0.0, 1.0) : 1.0;
    }

    double delaySamples(double milliseconds) const noexcept
    {
        return std::clamp(milliseconds * 0.001 * sampleRate, 4.0, maxDelay);
    }

    // §7 Constant-time for the long delay line: a few zeros cover the interpolator, and readDelay()
    // §7 treats everything older as silence, so the audio thread never clears megabytes of history.
    void clearHistory()
    {
        for (int i = 0; i < 4; ++i)
            for (const int channel : { 0, 1 })
            {
                delay.popSample(channel);
                delay.pushSample(channel, Sample(0));
            }
        recorded = kInitialRecorded;
        for (auto& stage : diffusers)
            stage.reset();
        oversampler.reset();
        loopLowpass.reset();
        shapers = previousShapers = {};
        colorFilter.reset();
    }

    // §7 Read-before-write, so position d returns the input from exactly d samples ago.
    Sample readHistory(int channel, double position)
    {
        position = std::clamp(position, 2.0, maxDelay);
        const Sample value = delay.popSample(channel, static_cast<Sample>(position), false);
        return position <= recorded ? value : Sample(0);
    }

    Sample readDelay(int channel, double mod)
    {
        const auto index = static_cast<std::size_t>(channel);
        // §7 Bends the modulation smoothly towards 45 % of the delay time, so the head never stops dead.
        const double limit = 0.45 * heads[index];
        const double offset = mod / std::sqrt(1.0 + (mod / limit) * (mod / limit)) - colorLatency;

        Sample echo = readHistory(channel, heads[index] + offset);
        if (splice.isSmoothing())
        {
            // §7 Holds the level for signals of the measured similarity: a plain crossfade would dip.
            const double in = splice.getCurrentValue();
            const double out = 1.0 - in;
            const double gain = 1.0 / std::sqrt(in * in + out * out + 2.0 * in * out * spliceSimilarity);
            echo = static_cast<Sample>(gain * out) * readHistory(channel, spliceFrom[index] + offset)
                 + static_cast<Sample>(gain * in) * echo;
        }
        delay.popSample(channel); // §7 moves the read pointer on by one sample
        return echo;
    }

    void updateDiffusion(double spreadNow, bool moving)
    {
        constexpr std::array<double, 4> baseSeconds {{ 0.007, 0.011, 0.017, 0.023 }};
        const double scale = (0.35 + 1.30 * spreadNow) * sampleRate;
        for (std::size_t i = 0; i < diffusers.size(); ++i)
        {
            const double length = std::max(2.0, baseSeconds[i] * scale);
            diffusers[i].setDelay(static_cast<Sample>(moving ? length : std::round(length)));
        }
        diffusionCoeff = static_cast<Sample>(0.55 + 0.30 * spreadNow);
    }

    Sample diffuse(int channel, Sample x, Sample amount)
    {
        Sample v = x;
        for (auto& stage : diffusers)
        {
            const Sample delayed = stage.popSample(channel);
            const Sample u = boundedState(v - diffusionCoeff * delayed);
            // §7 Feedback soft-clipper of the diffusion loop, one per stage (AGENTS.md section 7). It starts at 1.5
            // §7 (+3.5 dB) and never lets more than 2 (+6 dB) into the stage's delay.
            stage.pushSample(channel, softClip(u, Sample(2)));
            v = delayed + diffusionCoeff * u;
        }
        return x + amount * (v - x);
    }

    // §7 Runs Drive, filter and feedback clipper oversampled, because their harmonics would otherwise fold
    // §7 back into the audible range. Reads the echo from color[0] and color[1]. Leaves the coloured echo
    // §7 there and the feedback in color[2] and color[3]. readDelay() compensates the resampling latency.
    void processColor(int count)
    {
        const auto length = static_cast<std::size_t>(count);
        const std::array<double*, 4> channels {{ color[0].data(), color[1].data(), color[2].data(), color[3].data() }};
        juce::dsp::AudioBlock<double> base(channels.data(), 4, length);
        auto block = oversampler.processSamplesUp(base.getSubsetChannelBlock(0, 2));
        const std::array<double*, 4> x {{ block.getChannelPointer(0), block.getChannelPointer(1),
                                          block.getChannelPointer(2), block.getChannelPointer(3) }};
        const auto factor = oversampler.getOversamplingFactor();

        for (std::size_t n = 0; n < length; ++n)
        {
            if (cutoffHz.isSmoothing() || reso.isSmoothing())
                updateColorFilter(cutoffHz.getNextValue(), reso.getNextValue());
            const double d = static_cast<double>(drive.getNextValue());
            const double fade = static_cast<double>(typeFade.getNextValue());
            const double tailNow = static_cast<double>(tail.getNextValue());
            crossNow[n] = pingPong.getNextValue();
            const double cross = static_cast<double>(crossNow[n]);

            // §7 The feedback send is divided by the gain Drive gives to quiet signals. Drive therefore
            // §7 does not raise the gain of the echo loop.
            const double driveGain = quietGain(d, previousType) + fade * (quietGain(d, driveType) - quietGain(d, previousType));
            const double fb = static_cast<double>(feedback.getNextValue());
            const double sendL = fb / driveGain;
            const double sendR = (fb + static_cast<double>(feedbackOffset.getNextValue())) / driveGain;

            for (std::size_t i = n * factor; i < (n + 1) * factor; ++i)
            {
                for (std::size_t c = 0; c < 2; ++c)
                {
                    double shaped = driveShape(x[c][i], d, driveType, shapers[c]);
                    if (fade < 1.0) // §7 crossfade, so a Drive type change does not click
                    {
                        const double previous = driveShape(x[c][i], d, previousType, previousShapers[c]);
                        shaped = previous + fade * (shaped - previous);
                    }
                    x[c][i] = tailNow * guardedStep(colorFilter, static_cast<int>(c), shaped);
                }
                const double fromL = x[0][i] * sendL;
                const double fromR = x[1][i] * sendR;
                // §7 Feedback soft-clippers of the echo loop, left and right, also for Ping-Pong (AGENTS.md section 7).
                // §7 They act after the Feedback gain, start at 0.75 (-2.5 dB) and never send back more than 1 (0 dB),
                // §7 so 200 % Feedback cannot run away.
                x[2][i] = softClip(fromL + cross * (fromR - fromL));
                x[3][i] = softClip(fromR + cross * (fromL - fromR));
            }
        }

        oversampler.processSamplesDown(base);
        for (std::size_t c = 0; c < color.size(); ++c)
            for (std::size_t n = 0; n < length; ++n)
            {
                if (! isSafeState(color[c][n]))
                {
                    oversampler.reset();
                    color[c][n] = 0.0;
                }
                color[c][n] = guardedStep(loopLowpass, static_cast<int>(c), color[c][n]);
            }
    }

    static double tanhGain(double d, int type) noexcept
    {
        switch (type)
        {
            case static_cast<int>(DriveType::Overdrive):  return 1.5 + 6.5 * d;
            case static_cast<int>(DriveType::Distortion): return 3.0 + 12.0 * d;
            default:                                      return 1.5 + 5.0 * d;
        }
    }

    // §7 The gain of driveShape() around zero, where its curve is steepest.
    static double quietGain(double d, int type) noexcept
    {
        return type == static_cast<int>(DriveType::Limiter) ? 1.0 : 1.0 - d + d * tanhGain(d, type);
    }

    // §7 The saturation of the Drive knob, chosen by the user. At 0 % the echo passes unchanged.
    static double driveShape(double x, double d, int type, TanhShaper& shaper) noexcept
    {
        if (d <= 0.0)
            return x;

        if (type != static_cast<int>(DriveType::Limiter))
        {
            const double negativeCeiling = type == static_cast<int>(DriveType::Tube) ? 0.5 : 1.0;
            return (1.0 - d) * x + d * shaper.process(tanhGain(d, type) * x, negativeCeiling);
        }

        // §7 LIM, the limiter among the Drive types: starts at 1.4 (+2.9 dB) at low Drive and at 0.15 (-16.5 dB) at
        // §7 100 %, and never lets more than 1.5 (+3.5 dB) through.
        const double knee = 1.4 - 1.25 * d;
        const double a = std::abs(x);
        if (a <= knee) return x;
        const double ceiling = 1.5;
        const double shaped = knee + (ceiling - knee)
            * std::tanh((a - knee) / (ceiling - knee));
        return x < 0.0 ? -shaped : shaped;
    }

    // §7 The soft-clipper of all feedback loops: unchanged up to 75 % of the ceiling, then rounded off towards it.
    template <typename Value>
    static Value softClip(Value v, Value ceiling = Value(1)) noexcept
    {
        const Value knee = Value(0.75) * ceiling;
        const Value a = std::abs(v);
        if (a <= knee) return v;
        const Value shaped = knee + (ceiling - knee)
            * std::tanh((a - knee) / (ceiling - knee));
        return v < Value(0) ? -shaped : shaped;
    }

    template <typename Value>
    static bool isSafeState(Value state) noexcept
    {
        return isFiniteValue(state) && state >= Value(-100) && state <= Value(100);
    }

    template <typename Value>
    static Value boundedState(Value state) noexcept
    {
        return isSafeState(state) ? state : Value(0);
    }

    template <typename Filter, typename Value>
    static Value guardedStep(Filter& filter, int channel, Value x)
    {
        const Value state = filter.processSample(channel, x);
        if (isSafeState(state))
            return state;
        filter.reset();
        return Value(0);
    }

    void updateColorFilter(double cutoff, double resoNorm)
    {
        const double q = kMinResonance * std::pow(kMaxResonance / kMinResonance, std::clamp(resoNorm, 0.0, 1.0));
        colorFilter.setCutoffFrequency(std::clamp(cutoff, 20.0, sampleRate * 0.45));
        colorFilter.setQ(q);
    }

    double sampleRate = 44100.0;
    double maxDelay = 0.0;
    double recorded = kInitialRecorded; // §7 samples in the delay line since it was last cleared
    int driveType = 0, previousType = 0;

    juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> delay;
    std::array<double, 2> heads {}, spliceFrom {}; // §7 read positions in samples, left and right
    std::array<juce::dsp::FirstOrderTPTFilter<double>, 2> glides;
    juce::SmoothedValue<double> splice { 1.0 };
    double slip = 0.0, spliceSimilarity = 1.0;
    std::array<std::vector<float>, 2> matchOld, matchNew;
    int matchStep = 1;

    std::array<juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Linear>, 4> diffusers;
    Sample diffusionCoeff { 0 };
    bool wasDiffusing = false;

    // §7 Echo left and right, feedback left and right.
    std::array<std::array<double, kChunk>, 4> color {};
    std::array<Sample, kChunk> crossNow {};
    juce::dsp::Oversampling<double> oversampler { 4 };
    juce::dsp::LinkwitzRileyFilter<double> loopLowpass;
    double colorLatency = 0.0, wobbleScale = 0.0;
    std::array<TanhShaper, 2> shapers, previousShapers;
    ResonantBandpass colorFilter;

    juce::dsp::BallisticsFilter<double> envelope, duckEnvelope;
    juce::dsp::FirstOrderTPTFilter<double> rollLate, rollMix, duckGain, wobbleFilter;
    std::array<juce::dsp::Oscillator<double>, 2> lfo;
    juce::Random noise { 0x5EC0FFEE };

    juce::SmoothedValue<double> timeMs, offsetMs, env, wobble, lfoAmount, spread, reso;
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Multiplicative> cutoffHz;
    juce::SmoothedValue<Sample> feedback, feedbackOffset, pan, bounce, pingPong, drive, dryWet, diffusionAmount, gate, tail, typeFade;
};

} // §7 namespace echo_echo
