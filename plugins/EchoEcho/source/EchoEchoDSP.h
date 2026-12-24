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

// NaN and Inf have every exponent bit set. Unlike std::isfinite, this test
// survives the /fp:fast used by Release builds.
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
    bool keepPitch = false;           // opt-in, as in The Echo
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
    float dryWet = 1.0f;             // 100 % wet, as in The Echo
    float ducking = 0.0f;            
};

template <typename Sample>
class Engine final
{
public:
    Engine()
    {
        // The oscillators evaluate f(phase - pi), so these yield sin and cos of the phase.
        lfo[0].initialise([](double x) { return -std::sin(x); }, 1024);
        lfo[1].initialise([](double x) { return -std::cos(x); }, 1024);

        // JUCE ballistics times are 2*pi time constants.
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
        // Deterministic power-of-two ring buffer (no separate read/write
        // pointers to desync): writePos is the only cursor, and reads are
        // indexed relative to it plus the current chunk offset.
        const int neededSamples = static_cast<int>(std::ceil(sampleRate * maxSyncedDelaySeconds)) + 64;
        std::size_t ringSize = 256;
        while (ringSize < static_cast<std::size_t>(std::max(1, neededSamples)))
            ringSize <<= 1;
        delayBuffer[0].assign(ringSize, 0.0);
        delayBuffer[1].assign(ringSize, 0.0);
        delayMask = ringSize - 1;
        writePos = 0;
        maxDelay = static_cast<double>(ringSize - 8);

        for (auto& stage : diffusers)
        {
            stage.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate * 0.05)) + 8);
            stage.prepare(stereo);
        }

        // 8 times at 44.1 and 48 kHz, less at higher rates, which leave more room above the audible range.
        // The first stage decides what folds back just below Nyquist, and a lowpass after it keeps that out
        // of the feedback. Below 50 kHz that is close to the audible range, so there the stage is steeper
        // and the lowpass sits higher.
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
        // DC blocker for the feedback channels only (color[2]/color[3]): asymmetric
        // waveshaping (Tube/Tanh) in a short loop accumulates DC offset that
        // pushes the delay line into saturation; a 10 Hz highpass stops it at
        // the source without touching audio frequencies.
        dcBlocker.prepare({ sampleRate, blockSize, 2 });
        dcBlocker.setType(juce::dsp::FirstOrderTPTFilter<double>::Type::highpass);
        dcBlocker.setCutoffFrequency(10.0);
        // The steep stage and the lowpass delay 1 kHz by about 0.2 and 12 kHz by about 2 samples more than
        // getLatencyInSamples() reports. One whole sample covers that at low rates; the loopLowpass
        // still adds roughly half a sample of group delay at 96/192 kHz, so keep a 0.5-sample
        // allowance there too, otherwise short delays read up to a sample early.
        colorLatency = oversampler.getLatencyInSamples() + (lowRate ? 1.0 : 0.5);
        // One-pole coefficient for the feedback-send drive gain (50 ms tau).
        sendGainAlpha = 1.0 - std::exp(-1.0 / (0.05 * sampleRate));
        colorFilter.prepare(sampleRate * static_cast<double>(oversampler.getOversamplingFactor()));
        envelope.prepare(mono);
        duckEnvelope.prepare(mono);
        for (auto& oscillator : lfo)
            oscillator.prepare(mono);

        // Two cascaded lowpass stages for the wobble noise (one per filter channel).
        wobbleFilter.prepare(stereo);
        wobbleFilter.setCutoffFrequency(std::min(kWobbleHz, sampleRate * 0.45));
        // White noise through this lowpass gets quieter as the sample rate rises. This gain cancels
        // that and gives the delay modulation an RMS of kWobbleSeconds at 100 % Wobble.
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
        // The splice search reads the history at 96 kHz or less, so its cost stays bounded at higher rates.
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

    // Clears all audio history and snaps every smoother to the given parameters.
    void reset(const Params& params)
    {
        const Params p = sanitizeParams(params);

        // quietGain() is >= 1, so 1.0 is a safe floor: the first processColor()
        // snaps sendDriveGain up to the current driveGain instantly.
        sendDriveGain = 1.0;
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

    // After a state load: fades the old echoes out, then clears them. Audio-thread safe.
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

        // Uniform kChunk blocks: writePos advances once per sample inside
        // processChunk(), so the ring-buffer reads do not depend on chunk
        // boundaries and the output is independent of host block sizes.
        for (int start = 0; start < numSamples; start += std::min(numSamples - start, kChunk))
        {
            const int count = std::min(numSamples - start, kChunk);
            processChunk(p, diffusing, inL + start, inR + start, outL + start, outR + start, count);
        }
    }

private:
    void processChunk(const Params& p, bool diffusing, const Sample* inL, const Sample* inR,
                      Sample* outL, Sample* outR, int count)
    {
        // One sample at a time: read the echo, colour it, then write input +
        // feedback and advance writePos before the next read. The 4.0 read
        // floor is then always on already-written samples, feedback is
        // visible to the very next read, and nothing depends on chunk or
        // host block boundaries. processColor(1) is bit-identical to a
        // batched call: the oversampler stages, loopLowpass and dcBlocker
        // are all streaming.
        for (int n = 0; n < count; ++n)
        {
            const Sample xL = finiteOr(inL[n], Sample(0));
            const Sample xR = finiteOr(inR[n], Sample(0));

            // ---- delay-time modulation ----
            const double timeNow = timeMs.getNextValue();
            advanceHeads(p.keepPitch, { delaySamples(timeNow), delaySamples(timeNow + offsetMs.getNextValue()) });

            const double levelNow = std::min(4.0, static_cast<double>(std::max(std::abs(xL), std::abs(xR))));
            const double wobbleNow = guardedStep(
                wobbleFilter, 1, guardedStep(wobbleFilter, 0, noise.nextDouble() * 2.0 - 1.0));
            const double sharedMod = kEnvDepthSeconds * sampleRate * env.getNextValue() * guardedStep(envelope, 0, levelNow)
                                   + wobbleScale * wobble.getNextValue() * wobbleNow;
            // LFO depth is absolute in time: +-kLfoDepthSeconds at 100 %
            // Amount, independent of the delay time and (via the
            // seconds -> samples conversion) of the sample rate. The
            // manual only says Amount "sets the amount of LFO" and
            // publishes no depth, so the maximum is a code convention,
            // not a manual fact. readDelay() still bends the summed
            // modulation near very short delays so the effective delay
            // never crosses zero; that is physical headroom, it does
            // not scale the knob.
            const double lfoDepthSamples = kLfoDepthSeconds * sampleRate * lfoAmount.getNextValue();
            const double modL = sharedMod + lfoDepthSamples * lfo[0].processSample(0.0);
            const double modR = sharedMod + lfoDepthSamples * lfo[1].processSample(0.0);

            // ---- delay read and diffusion ----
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
            color[0][0] = static_cast<double>(echoL);
            color[1][0] = static_cast<double>(echoR);
            crossNow[0] = pingPong.getNextValue();
            processColor(1);
            const Sample colorL = static_cast<Sample>(color[0][0]);
            const Sample colorR = static_cast<Sample>(color[1][0]);

            // ---- roll / trigger gating and input injection ----
            const double late = guardedStep(rollLate, 0, static_cast<double>(p.roll));
            gate.setTargetValue(gateTarget(p, late));
            const Sample gateNow = gate.getNextValue();
            const Sample rollMixNow = static_cast<Sample>(guardedStep(rollMix, 0, rollMixTarget(p, late)));
            const Sample cross = crossNow[0];
            const Sample bounceNow = bounce.getNextValue();
            const Sample monoIn = (xL + xR) * Sample(0.5);
            const Sample injL = xL + cross * (monoIn * (Sample(1) - bounceNow) * Sample(0.5) - xL);
            const Sample injR = xR + cross * (monoIn * (Sample(1) + bounceNow) * Sample(0.5) - xR);
            delayBuffer[0][writePos] = clampedFeedback(injL * gateNow + static_cast<Sample>(color[2][0]));
            delayBuffer[1][writePos] = clampedFeedback(injR * gateNow + static_cast<Sample>(color[3][0]));
            writePos = (writePos + 1) & delayMask;

            // ---- output ----
            const double duckTarget = 1.0 - static_cast<double>(p.ducking)
                * std::min(1.0, 2.0 * guardedStep(duckEnvelope, 0, levelNow));
            const Sample duckNow = static_cast<Sample>(guardedStep(duckGain, 0, duckTarget));

            const Sample wetL = (Sample(1) - rollMixNow) * xL + rollMixNow * colorL;
            const Sample wetR = (Sample(1) - rollMixNow) * xR + rollMixNow * colorR;
            // No output pan here: the manual describes Pan under
            // Ping-Pong (width + initial side), so Pan only controls
            // the ping-pong bounce (see the injection above). Panning
            // the wet output in normal mode made Pan do two different
            // things.
            const Sample dw = dryWet.getNextValue();
            outL[n] = xL * (Sample(1) - dw) + wetL * duckNow * dw;
            outR[n] = xR * (Sample(1) - dw) + wetR * duckNow * dw;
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
    static constexpr double kWobbleSeconds = 0.0005; // 0.5 ms RMS at 100 % Wobble
    // Modulation depths are absolute in time (seconds), never a
    // fraction of the delay time. Env: +-10 ms at Env +-100 % with a
    // full-scale (1.0) envelope. LFO: +-5 ms at Amount 100 % (the depth
    // the old +-2 %-of-delay law gave at the 250 ms default Time).
    static constexpr double kEnvDepthSeconds = 0.010;
    static constexpr double kLfoDepthSeconds = 0.005;
    static constexpr double kSpliceSeconds = 0.025;
    static constexpr int kCoarse = 4; // the splice search tries every 4th offset, then those next to the best

    void resetHeads(const std::array<double, 2>& target)
    {
        heads = spliceFrom = target;
        slip = 0.0;
        splice.setCurrentAndTargetValue(1.0);
        for (std::size_t i = 0; i < glides.size(); ++i)
            glides[i].reset(target[i]);
    }

    // Moves both read heads towards their target. With Keep Pitch the heads splice to the new time,
    // otherwise they glide there.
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

        // One sample of hysteresis: sub-sample jitter in the target (automation, BPM
        // rounding) must not re-trigger a splice on every sample.
        if (std::abs(target[0] + slip - heads[0]) > 1.0 || std::abs(target[1] + slip - heads[1]) > 1.0)
        {
            spliceFrom = heads;
            slip = findSplicePoint(target);
            splice.setCurrentAndTargetValue(0.0);
            splice.setTargetValue(1.0);
        }
        else
        {
            // Return from the splice point to the exact time, at 0.2 % (3.5 cents) speed change.
            slip -= std::clamp(slip, -0.002, 0.002);
        }
        for (std::size_t i = 0; i < heads.size(); ++i)
        {
            heads[i] = target[i] + slip;
            glides[i].reset(heads[i]);
        }
    }

    // Looks up to 5 ms around the target for the offset where the new audio lines up best with the
    // old audio, so that the two do not cancel during the crossfade. One offset serves both
    // channels, which keeps the stereo image. Also stores how similar the two signals are.
    // Lengths and offsets in here count steps of matchStep samples.
    double findSplicePoint(const std::array<double, 2>& target)
    {
        // prepare() fills these; process() before prepare() (or a size mismatch) must
        // never index empty vectors or underflow the size subtraction below.
        if (matchStep <= 0 || matchOld.size() < heads.size() || matchNew.size() < heads.size()
            || matchOld[0].empty() || matchNew[0].empty() || matchOld[1].empty() || matchNew[1].empty()
            || matchNew[0].size() < matchOld[0].size() || matchNew[1].size() < matchOld[1].size())
            return 0.0;

        const int length = static_cast<int>(matchOld[0].size());
        const int excess = std::min(static_cast<int>(matchNew[0].size() - matchOld[0].size()),
                                    static_cast<int>(matchNew[1].size() - matchOld[1].size()));
        const int range = std::max(0, std::min(excess / 2,
            static_cast<int>(0.25 * std::min(target[0], target[1]) / static_cast<double>(matchStep))));
        for (std::size_t i = 0; i < heads.size(); ++i)
        {
            // The samples the heads are about to play, or the latest ones if those do not exist yet.
            constexpr double newest = kChunk + 2.0;
            const double firstNew = target[i] - static_cast<double>(range * matchStep);
            const double ahead = std::min({ static_cast<double>(length * matchStep), spliceFrom[i] - newest, firstNew - newest });
            const auto channel = static_cast<int>(i);
            // Probe the same samples readDelay() will output: it reads at
            // head + offset with offset already reduced by colorLatency.
            // Searching without that shift aligns the wrong phase at high
            // oversampling latency. readHistory() clamps the shifted
            // positions safely into [4, maxDelay].
            for (int k = 0; k < length; ++k)
                matchOld[i][static_cast<std::size_t>(k)] = static_cast<float>(
                    readHistory(channel, spliceFrom[i] - colorLatency - ahead
                                     + static_cast<double>(k * matchStep)));
            for (int k = 0; k < length + 2 * range; ++k)
                matchNew[i][static_cast<std::size_t>(k)] = static_cast<float>(
                    readHistory(channel, firstNew - colorLatency - ahead
                                     + static_cast<double>(k * matchStep)));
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

    // A tanh curve with antiderivative anti-aliasing: the exact average of the curve between two inputs.
    // The path from the last input to this one is taken in two halves. Weighting them 1:2:1 with the
    // half before removes more aliasing than one average over the whole step.
    // negativeCeiling below 1 clips the negative half of the wave earlier, which adds even harmonics.
    // The curve is steepest at zero, where its gain is 1.
    struct TanhShaper
    {
        // Seeds the antiderivative state from the actual signal, so the first
        // sample after a reset returns the steady-state curve value instead of
        // integrating from zero, which made (nextArea - 0) / step ring through
        // the resonant bandpass on a Drive type switch.
        void resetTo(double x, double negativeCeiling) noexcept
        {
            const double ceiling = x < 0.0 && negativeCeiling > 0.0 ? negativeCeiling : 1.0;
            lastX = x;
            lastArea = area(x, negativeCeiling);
            lastHalf = ceiling * std::tanh(x / ceiling);
            initialized = true;
        }

        double process(double x, double negativeCeiling) noexcept
        {
            if (! initialized)
            {
                resetTo(x, negativeCeiling);
                return lastHalf;
            }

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

        // Integral of ceiling * tanh(x / ceiling), written so that it cannot overflow.
        static double area(double x, double negativeCeiling) noexcept
        {
            const double ceiling = x < 0.0 ? negativeCeiling : 1.0;
            const double a = std::abs(x) / ceiling;
            return ceiling * ceiling * (a + std::log(1.0 + std::exp(-2.0 * a)) - 0.693147180559945309417);
        }

        double lastX = 0.0, lastArea = 0.0, lastHalf = 0.0;
        bool initialized = false;
    };

    // State-variable bandpass with the same TPT structure as juce::dsp::StateVariableTPTFilter, which
    // has no place for a soft-clipper inside its resonance loop.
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
            s1 = boundedState(softClip(g * high + band, ceiling));
            s2 = boundedState(softClip(g * band + low, ceiling));
            return damping * band; // unity gain at the centre frequency
        }

    private:
        void update()
        {
            damping = 1.0 / q;
            h = 1.0 / (1.0 + damping * g + g * g);
            // A 0 dB sine drives the states up to Q * sqrt(1 + g^2); that is where saturation starts.
            // Cap at 2.0: at Q 8 the uncapped ceiling reached 10.67, letting the states
            // store resonant energy that discharged abruptly when parameters moved.
            ceiling = std::min(2.0, (4.0 / 3.0) * std::max(1.0, q) * std::sqrt(1.0 + g * g));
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
        p.dryWet = bounded(p.dryWet, 0.0f, 1.0f, 1.0f);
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

        // Keep Pitch crossfades straight to the new time; only the glide needs a ramped target.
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
        // Ping-Pong start side: linear pan law. Pan 0 splits the input
        // equally, +-1 puts the first repeat hard on one side. A forced
        // minimum width made Pan 0 a 75/25 left-biased split instead of
        // an equal one.
        set(bounce, static_cast<Sample>(p.pan));
        set(pingPong, p.pingPong ? Sample(1) : Sample(0));
        set(drive, static_cast<Sample>(p.drive));
        set(dryWet, static_cast<Sample>(p.dryWet));
        set(diffusionAmount, p.diffusionOn ? static_cast<Sample>(p.diffusionAmount) : Sample(0));

        for (auto& oscillator : lfo)
            oscillator.setFrequency(static_cast<double>(p.lfoRateHz), snap);

        // The roll loop engages after roughly one echo repeat.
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
        // Heads must stay clear of the oversampler latency and of a full
        // chunk of pending writes: at least kChunk + 6 samples, and
        // colorLatency + 8. At 44.1 kHz that is 38 samples (0.86 ms),
        // still below the 1.0 ms UI minimum, so process() can always
        // run uniform kChunk blocks.
        const double minDelaySamples = std::min(
            std::max(colorLatency + 8.0, static_cast<double>(kChunk + 6)), maxDelay);
        return std::clamp(milliseconds * 0.001 * sampleRate, minDelaySamples, maxDelay);
    }

    // Zero the whole ring buffer and resynchronise the write position.
    // Pushing only a few zeros was not enough: recorded counts read
    // iterations, which run up to a chunk ahead of the pushes, so with a
    // delay shorter than that lag readHistory() could pass the
    // position <= recorded check and read stale pre-clear audio.
    void clearHistory()
    {
        if (! delayBuffer[0].empty())
            std::fill(delayBuffer[0].begin(), delayBuffer[0].end(), 0.0);
        if (! delayBuffer[1].empty())
            std::fill(delayBuffer[1].begin(), delayBuffer[1].end(), 0.0);
        writePos = 0;
        recorded = kInitialRecorded;
        for (auto& stage : diffusers)
            stage.reset();
        oversampler.reset();
        loopLowpass.reset();
        shapers = previousShapers = {};
        colorFilter.reset();
        dcBlocker.reset();
    }

    // Causal ring-buffer read: samples at index (writePos - delay),
    // using Lagrange3rd interpolation. writePos advances once per
    // sample, immediately after the read, so a 4.0 floor keeps every
    // Lagrange tap on already-written samples regardless of chunk size.
    // Never advances any cursor: both taps in readDelay() share the same
    // read position, and findSplicePoint() probes without moving it.
    Sample readRingBuffer(int channel, double delayInSamples) const
    {
        if (channel < 0 || channel > 1 || maxDelay <= 0.0 || delayMask == 0)
            return Sample(0);

        delayInSamples = std::clamp(delayInSamples, 4.0, maxDelay);
        const double readIdx = static_cast<double>(writePos) - delayInSamples;
        const std::vector<double>& buf = delayBuffer[static_cast<std::size_t>(channel)];
        const auto wrapped = [this](double idx) -> std::size_t
        {
            // floor(idx) is in [-(size - 8), size - 1]; adding size once and
            // masking wraps both signs into [0, size - 1].
            return (static_cast<std::size_t>(std::floor(idx)) + delayMask + 1) & delayMask;
        };
        const std::size_t base = wrapped(readIdx);
        const double t = readIdx - std::floor(readIdx);
        // Lagrange3rd taps at base - 1, base, base + 1, base + 2, evaluated
        // at t between base and base + 1 (same basis as JUCE's DelayLine).
        const double x0 = buf[(base - 1) & delayMask];
        const double x1 = buf[base];
        const double x2 = buf[(base + 1) & delayMask];
        const double x3 = buf[(base + 2) & delayMask];
        return static_cast<Sample>(
            -t * (t - 1.0) * (t - 2.0) / 6.0 * x0
            + (t + 1.0) * (t - 1.0) * (t - 2.0) / 2.0 * x1
            - (t + 1.0) * t * (t - 2.0) / 2.0 * x2
            + (t + 1.0) * t * (t - 1.0) / 6.0 * x3);
    }

    // Wrapper used by findSplicePoint(): probes are taken before the
    // current sample is written, so the 4.0 floor keeps them on
    // already-written samples.
    Sample readHistory(int channel, double position) const
    {
        if (channel < 0 || channel > 1 || maxDelay <= 0.0)
            return Sample(0);
        position = std::clamp(position, 4.0, maxDelay);
        return position <= recorded ? readRingBuffer(channel, position) : Sample(0);
    }

    Sample readDelay(int channel, double mod)
    {
        if (channel < 0 || channel > 1)
            return Sample(0);

        const auto index = static_cast<std::size_t>(channel);
        // Bends the modulation smoothly towards 45 % of the delay time, so the head never stops dead.
        const double limit = 0.45 * heads[index];
        const double offset = mod / std::sqrt(1.0 + (mod / limit) * (mod / limit)) - colorLatency;

        // Both taps are read from the same writePos, so they share one
        // read index; writePos advances once per sample after both taps.
        Sample echo = readRingBuffer(channel, heads[index] + offset);
        if (splice.isSmoothing())
        {
            // Holds the level for signals of the measured similarity: a plain crossfade would dip.
            // The similarity compensation exceeds unity (up to 1.414x, +3 dB) for uncorrelated
            // signals, so clamp it: splicing must never inject energy into the feedback loop.
            // With in + out == 1 and gain <= 1, the weights satisfy
            // (gain * out) + (gain * in) == gain <= 1.0 at all times.
            const double in = splice.getCurrentValue();
            const double out = 1.0 - in;
            const double gain = std::min(1.0, 1.0 / std::sqrt(in * in + out * out
                                                            + 2.0 * in * out * spliceSimilarity));
            echo = static_cast<Sample>(gain * out) * readRingBuffer(channel, spliceFrom[index] + offset)
                 + static_cast<Sample>(gain * in) * echo;
        }
        return echo;
    }

    void updateDiffusion(double spreadNow, bool moving)
    {
        // Schroeder allpass bank: prime delay lengths (7 / 11 / 17 / 23 ms
        // at Spread 50 %, so repeats never coincide), Spread only scales
        // those lengths (0.35x-1.65x) and never touches the coefficient,
        // so Amount and Spread stay independent controls (the manual
        // describes Amount as adding near repeats and Spread as spacing
        // them wider). The coefficient 0.7 is the standard Schroeder
        // value chosen here; the manual publishes no diffusion numbers.
        constexpr std::array<double, 4> baseSeconds {{ 0.007, 0.011, 0.017, 0.023 }};
        const double scale = (0.35 + 1.30 * spreadNow) * sampleRate;
        for (std::size_t i = 0; i < diffusers.size(); ++i)
        {
            const double length = std::max(2.0, baseSeconds[i] * scale);
            diffusers[i].setDelay(static_cast<Sample>(moving ? length : std::round(length)));
        }
        diffusionCoeff = kDiffusionCoeff;
    }

    Sample diffuse(int channel, Sample x, Sample amount)
    {
        Sample v = x;
        for (auto& stage : diffusers)
        {
            const Sample delayed = stage.popSample(channel);
            const Sample u = boundedState(v - diffusionCoeff * delayed);
            stage.pushSample(channel, softClip(u, Sample(2)));
            v = delayed + diffusionCoeff * u;
        }
        return x + amount * (v - x);
    }

    // Runs Drive, filter and feedback clipper oversampled, because their harmonics would otherwise fold
    // back into the audible range. Reads the echo from color[0] and color[1]. Leaves the coloured echo
    // there and the feedback in color[2] and color[3]. readDelay() compensates the resampling latency.
    void processColor(int count)
    {
        if (count <= 0 || count > kChunk)
            return;

        const auto length = static_cast<std::size_t>(count);
        // The oversampler was built for four channels, so give it valid input on all four.
        // Channels 2 and 3 carry feedback, not input: zero them here and overwrite every
        // upsampled sample with the feedback below before downsampling. Upsampling only
        // a 2-channel subset left channels 2 and 3 dependent on whatever the stage
        // buffers happened to hold, and downsampling all four read that state back.
        std::fill(color[2].begin(), color[2].begin() + static_cast<std::ptrdiff_t>(length), 0.0);
        std::fill(color[3].begin(), color[3].begin() + static_cast<std::ptrdiff_t>(length), 0.0);

        const std::array<double*, 4> channels {{ color[0].data(), color[1].data(), color[2].data(), color[3].data() }};
        juce::dsp::AudioBlock<double> base(channels.data(), 4, length);
        auto block = oversampler.processSamplesUp(base);
        const auto factor = oversampler.getOversamplingFactor();
        // processSamplesUp() returns an empty block when not ready (process() before
        // prepare()); only touch x[0]..x[3] when the block really has all four
        // channels and at least length * factor samples.
        const bool blockValid = factor > 0 && block.getNumChannels() >= 4
                             && block.getNumSamples() >= length * factor;

        if (blockValid)
        {
            const std::array<double*, 4> x {{ block.getChannelPointer(0), block.getChannelPointer(1),
                                              block.getChannelPointer(2), block.getChannelPointer(3) }};

            for (std::size_t n = 0; n < length; ++n)
            {
                if (cutoffHz.isSmoothing() || reso.isSmoothing())
                    updateColorFilter(cutoffHz.getNextValue(), reso.getNextValue());
                const double d = static_cast<double>(drive.getNextValue());
                const double fade = static_cast<double>(typeFade.getNextValue());
                const double tailNow = static_cast<double>(tail.getNextValue());
                // crossNow[n] was advanced in processChunk()'s read loop,
                // where the input injection also needs it.
                const double cross = static_cast<double>(crossNow[n]);

                // The feedback send is divided by the gain Drive gives to quiet signals. Drive therefore
                // does not raise the gain of the echo loop.
                const double driveGain = quietGain(d, previousType) + fade * (quietGain(d, driveType) - quietGain(d, previousType));
                // Follow driveGain instantly upward (the send drops, which is safe), but lag it
                // downward: turning Drive down must not raise the send up to 15x while loud
                // saturated audio is still circulating, which is what the raw divisor did.
                // Steady state is unchanged, so Drive still does not alter the feedback decay.
                if (driveGain >= sendDriveGain)
                    sendDriveGain = driveGain;
                else
                    sendDriveGain += (driveGain - sendDriveGain) * sendGainAlpha;
                const double safeDriveGain = sendDriveGain;
                const double fbL = static_cast<double>(feedback.getNextValue());
                // Offset R is an additive +-100 % on the left feedback,
                // clamped to the feedback amount range [0, 1]: the right
                // channel never exceeds 100 % feedback (no 200 % on the
                // right) and never goes negative either.
                const double fbR = std::clamp(fbL + static_cast<double>(feedbackOffset.getNextValue()), 0.0, 1.0);
                // The feedback gain is used as given, divided by the
                // drive gain only. The loop is bounded physically by the
                // static softClip on the feedback product below
                // (docs/DSP_RULES.md rule 2), not by any parameter cap.
                const double sendL = fbL / safeDriveGain;
                const double sendR = fbR / safeDriveGain;

                for (std::size_t i = n * factor; i < (n + 1) * factor; ++i)
                {
                    for (std::size_t c = 0; c < 2; ++c)
                    {
                        double shaped = driveShape(x[c][i], d, driveType, shapers[c]);
                        if (fade < 1.0) // crossfade, so a Drive type change does not click
                        {
                            const double previous = driveShape(x[c][i], d, previousType, previousShapers[c]);
                            shaped = previous + fade * (shaped - previous);
                        }
                        x[c][i] = tailNow * guardedStep(colorFilter, static_cast<int>(c), shaped);
                    }
                    const double fromL = x[0][i] * sendL;
                    const double fromR = x[1][i] * sendR;
                    // Soft-clip the feedback product (delayed * feedback)
                    // right before the write back into the delay buffer:
                    // the loop's self-oscillation is bounded physically,
                    // with no parameter cap, AGC, or output limiter. The
                    // ceiling is 0.35 (~-9 dBFS), but never above
                    // 0.85 / driveGain: the wet output takes the shaped
                    // signal directly, and a saturated 1 ms loop boosted
                    // by the shaper's small-signal gain would otherwise
                    // push it to 0 dBFS. Feedback itself stays true
                    // (sendL/sendR above); only the writeback bound
                    // accounts for the shaper gain.
                    const double feedbackCeiling = std::min(0.35, 0.85 / safeDriveGain);
                    x[2][i] = softClip(fromL + cross * (fromR - fromL), feedbackCeiling);
                    x[3][i] = softClip(fromR + cross * (fromL - fromR), feedbackCeiling);
                }
            }

            oversampler.processSamplesDown(base);
        }
        for (std::size_t c = 0; c < color.size(); ++c)
            for (std::size_t n = 0; n < length; ++n)
            {
                if (! isSafeState(color[c][n]))
                {
                    oversampler.reset();
                    color[c][n] = 0.0;
                }
                color[c][n] = guardedStep(loopLowpass, static_cast<int>(c), color[c][n]);
                // Feedback channels only: strip DC from the circulating signal
                // before it re-enters the delay line.
                if (c >= 2)
                    color[c][n] = guardedStep(dcBlocker, static_cast<int>(c - 2), color[c][n]);
            }
    }

    // Input gain into the tanh shaper, unity at d == 0. The four modes
    // mirror The Echo's Color section (LIM / OVDR / DIST / TUBE); its
    // manual publishes no numeric gains, so the maxima follow the
    // saturation practice they model: overdrive stays transparent
    // (max +12 dB), distortion goes harder (max +18 dB), tube stays in
    // the even-harmonic zone (max +12 dB, asymmetry from the 0.5
    // negative ceiling in driveShape()).
    static double tanhGain(double d, int type) noexcept
    {
        switch (type)
        {
            case static_cast<int>(DriveType::Overdrive):  return 1.0 + 3.0 * d; // max 4x (+12 dB)
            case static_cast<int>(DriveType::Distortion): return 1.0 + 7.0 * d; // max 8x (+18 dB)
            default:                                      return 1.0 + 3.0 * d; // Tube: max 4x (+12 dB)
        }
    }

    // The gain of driveShape() around zero, where its curve is steepest.
    static double quietGain(double d, int type) noexcept
    {
        return type == static_cast<int>(DriveType::Limiter) ? 1.0 : 1.0 - d + d * tanhGain(d, type);
    }

    static double driveShape(double x, double d, int type, TanhShaper& shaper) noexcept
    {
        if (d <= 0.0)
            return x;

        if (type != static_cast<int>(DriveType::Limiter))
        {
            const double negativeCeiling = type == static_cast<int>(DriveType::Tube) ? 0.5 : 1.0;
            return (1.0 - d) * x + d * shaper.process(tanhGain(d, type) * x, negativeCeiling);
        }

        // Unity-gain soft limiter: transparent below the knee, asymptote
        // at 0 dBFS. The knee moves from -2.5 dBFS (d == 0) down to
        // -12 dBFS (d == 1), so full Drive only catches loud peaks.
        const double knee = 0.75 - 0.5 * d;
        const double a = std::abs(x);
        if (a <= knee) return x;
        const double ceiling = 1.0;
        const double shaped = knee + (ceiling - knee)
            * std::tanh((a - knee) / (ceiling - knee));
        return x < 0.0 ? -shaped : shaped;
    }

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

    // Safety clamp for the feedback write path only: even 200 % Feedback at
    // Q 8.0 cannot push more than +/-2 into the delay line. This stays a hard
    // clamp, not a soft-clip: the write carries the (possibly loud) input
    // injection, and soft-clipping it at base rate would distort loud inputs
    // before the oversampled stage. Saturation is already smooth there
    // (processColor() soft-clips the feedback to +/-1), and the >100 %
    // feedback damping keeps 1 ms self-oscillation near 0 dBFS.
    template <typename Value>
    static Value clampedFeedback(Value state) noexcept
    {
        return std::clamp(boundedState(state), Value(-2), Value(2));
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
    double recorded = kInitialRecorded; // samples in the delay line since it was last cleared
    int driveType = 0, previousType = 0;

    // Power-of-two stereo ring buffer for the main delay line. writePos is
    // the next index to write; reads use (writePos - delay).
    std::array<std::vector<double>, 2> delayBuffer;
    std::size_t delayMask = 0;
    std::size_t writePos = 0;
    std::array<double, 2> heads {}, spliceFrom {}; // read positions in samples, left and right
    std::array<juce::dsp::FirstOrderTPTFilter<double>, 2> glides;
    juce::SmoothedValue<double> splice { 1.0 };
    double slip = 0.0, spliceSimilarity = 1.0;
    std::array<std::vector<float>, 2> matchOld, matchNew;
    int matchStep = 1;

    std::array<juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Linear>, 4> diffusers;
    static constexpr Sample kDiffusionCoeff { static_cast<Sample>(0.7) };
    Sample diffusionCoeff { kDiffusionCoeff };
    bool wasDiffusing = false;

    // Echo left and right, feedback left and right.
    std::array<std::array<double, kChunk>, 4> color {};
    std::array<Sample, kChunk> crossNow {};
    juce::dsp::Oversampling<double> oversampler { 4 };
    juce::dsp::LinkwitzRileyFilter<double> loopLowpass;
    double colorLatency = 0.0, wobbleScale = 0.0;
    double sendDriveGain = 1.0, sendGainAlpha = 0.0; // slew-limited driveGain for the feedback send
    juce::dsp::FirstOrderTPTFilter<double> dcBlocker; // 10 Hz highpass on the feedback channels only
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

} // namespace echo_echo
