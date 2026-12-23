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
        delay.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate * maxSyncedDelaySeconds)) + 64);
        delay.prepare(stereo);
        maxDelay = static_cast<double>(delay.getMaximumDelayInSamples() - 8);

        for (auto& stage : diffusers)
        {
            stage.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate * 0.05)) + 8);
            stage.prepare(stereo);
        }

        colorFilter.prepare(stereo);
        envelope.prepare(mono);
        duckEnvelope.prepare(mono);
        for (auto& oscillator : lfo)
            oscillator.prepare(mono);

        // Two cascaded lowpass stages for the wobble noise (one per filter channel).
        wobbleFilter.prepare(stereo);
        wobbleFilter.setCutoffFrequency(std::min(2.5, sampleRate * 0.45));

        const auto prepareSmoother = [this, &mono](auto& filter, double tauSeconds)
        {
            filter.prepare(mono);
            filter.setCutoffFrequency(std::min(1.0 / (twoPi * tauSeconds), sampleRate * 0.45));
        };
        prepareSmoother(rollLate, 0.250);
        prepareSmoother(rollMix, 0.030);
        prepareSmoother(duckGain, 0.040);
        for (auto& head : heads)
        {
            prepareSmoother(head.glide, 0.060);
            head.fade.reset(sampleRate, 0.008);
        }

        for (auto* value : { &timeMs, &offsetMs, &env, &wobble, &lfoAmount, &spread, &reso })
            value->reset(sampleRate, 0.05);
        for (auto* value : { &feedback, &feedbackOffset, &pan, &pingPong, &drive, &dryWet, &diffusionAmount })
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

        heads[0].reset(delaySamples(p.timeMs));
        heads[1].reset(delaySamples(p.timeMs + p.offsetMs));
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
        }

        for (int n = 0; n < numSamples; ++n)
        {
            const Sample xL = finiteOr(inL[n], Sample(0));
            const Sample xR = finiteOr(inR[n], Sample(0));

            // ---- roll / trigger gating ----
            const double late = guardedStep(rollLate, 0, static_cast<double>(p.roll));
            gate.setTargetValue(gateTarget(p, late));
            const Sample gateNow = gate.getNextValue();
            const Sample rollMixNow = static_cast<Sample>(guardedStep(rollMix, 0, rollMixTarget(p, late)));

            if ((n & 15) == 0 && (cutoffHz.isSmoothing() || reso.isSmoothing()))
            {
                const int step = std::min(16, numSamples - n);
                updateColorFilter(cutoffHz.skip(step), reso.skip(step));
            }
            if (spread.isSmoothing())
            {
                const double spreadNow = spread.getNextValue();
                updateDiffusion(spreadNow, spread.isSmoothing());
            }

            // ---- delay-time modulation ----
            const double level = std::min(4.0, static_cast<double>(std::max(std::abs(xL), std::abs(xR))));
            const double wobbleNow = guardedStep(
                wobbleFilter, 1, guardedStep(wobbleFilter, 0, noise.nextDouble() * 2.0 - 1.0));
            const double sharedMod = sampleRate * (0.010 * env.getNextValue() * guardedStep(envelope, 0, level)
                                                   + 0.004 * wobble.getNextValue() * wobbleNow);
            const double lfoDepth = sampleRate * 0.004 * lfoAmount.getNextValue();
            const double modL = sharedMod + lfoDepth * lfo[0].processSample(0.0);
            const double modR = sharedMod + lfoDepth * lfo[1].processSample(0.0);

            const double timeNow = timeMs.getNextValue();
            heads[0].advance(p.keepPitch, delaySamples(timeNow));
            heads[1].advance(p.keepPitch, delaySamples(timeNow + offsetMs.getNextValue()));

            Sample echoL = readDelay(0, modL);
            Sample echoR = readDelay(1, modR);
            if (diffusing)
            {
                const Sample amount = diffusionAmount.getNextValue();
                echoL = diffuse(0, echoL, amount);
                echoR = diffuse(1, echoR, amount);
            }

            const Sample driveNow = drive.getNextValue();
            const Sample typeNow = typeFade.getNextValue();
            const Sample tailNow = tail.getNextValue();
            const Sample colorL = tailNow * guardedStep(colorFilter, 0, shapeWithFade(echoL, driveNow, typeNow));
            const Sample colorR = tailNow * guardedStep(colorFilter, 1, shapeWithFade(echoR, driveNow, typeNow));
            if (tailNow <= Sample(0))
            {
                clearHistory();
                tail.setCurrentAndTargetValue(Sample(1));
            }

            // ---- feedback, input injection and delay write ----
            const Sample fb = feedback.getNextValue();
            const Sample fbFromL = colorL * fb;
            const Sample fbFromR = colorR * (fb + feedbackOffset.getNextValue());
            const Sample cross = pingPong.getNextValue();
            const Sample intoL = softClip(fbFromL + cross * (fbFromR - fbFromL)); // §7: echo / ping-pong loop saturation
            const Sample intoR = softClip(fbFromR + cross * (fbFromL - fbFromR)); // §7: echo / ping-pong loop saturation

            const Sample panNow = pan.getNextValue();
            const Sample monoIn = (xL + xR) * Sample(0.5);
            const Sample injL = xL + cross * (monoIn * (Sample(1) - panNow) * Sample(0.5) - xL);
            const Sample injR = xR + cross * (monoIn * (Sample(1) + panNow) * Sample(0.5) - xR);
            delay.pushSample(0, boundedState(injL * gateNow + intoL));
            delay.pushSample(1, boundedState(injR * gateNow + intoR));
            recorded += 1.0;

            // ---- output ----
            const double duckTarget = 1.0 - static_cast<double>(p.ducking)
                * std::min(1.0, 2.0 * guardedStep(duckEnvelope, 0, level)); // §7: bounds the Ducking control amount, not the audio
            const Sample duckNow = static_cast<Sample>(guardedStep(duckGain, 0, duckTarget));

            const Sample wetL = (Sample(1) - rollMixNow) * xL + rollMixNow * colorL;
            const Sample wetR = (Sample(1) - rollMixNow) * xR + rollMixNow * colorR;
            const Sample balanceL = Sample(1) - (Sample(1) - cross) * std::max(panNow, Sample(0));
            const Sample balanceR = Sample(1) + (Sample(1) - cross) * std::min(panNow, Sample(0));

            const Sample dw = dryWet.getNextValue();
            outL[n] = xL * (Sample(1) - dw) + wetL * balanceL * duckNow * dw;
            outR[n] = xR * (Sample(1) - dw) + wetR * balanceR * duckNow * dw;
        }
    }

private:
    static constexpr double twoPi = juce::MathConstants<double>::twoPi;
    static constexpr double kMinResonance = 0.7071067811865476;
    static constexpr double kMaxResonance = 8.0;
    static constexpr double kInitialRecorded = 2.0;

    // One read head per channel: "Keep Pitch" crossfades to a new time, otherwise the head glides.
    struct DelayHead
    {
        void reset(double samples)
        {
            current = from = to = samples;
            fade.setCurrentAndTargetValue(1.0);
            glide.reset(samples);
        }

        void advance(bool keepPitch, double target)
        {
            if (fade.isSmoothing())
            {
                fade.getNextValue();
                if (! fade.isSmoothing())
                {
                    current = to;
                    glide.reset(current);
                }
            }
            else if (! keepPitch)
            {
                current = glide.processSample(0, target);
                if (! isFiniteValue(current)) // §7: this is a memory read position
                    reset(target);
            }
            else if (std::abs(target - current) > 0.5)
            {
                from = current;
                to = target;
                fade.setCurrentAndTargetValue(0.0);
                fade.setTargetValue(1.0);
            }
            else
            {
                current = target;
                glide.reset(current);
            }
        }

        double current = 0.0, from = 0.0, to = 0.0;
        juce::SmoothedValue<double> fade { 1.0 };
        juce::dsp::FirstOrderTPTFilter<double> glide;
    };

    // State-variable bandpass with the same TPT structure as juce::dsp::StateVariableTPTFilter, which
    // has no place for a soft-clipper inside its resonance loop.
    // §7: here both integrator states are saturated. That can only remove energy, so the filter is
    // stable at every setting. From Q 1 upwards its output never exceeds 1.89 or the peak of its own
    // input, whichever is larger. A sine up to 0 dB stays in the linear range.
    struct ResonantBandpass
    {
        void prepare(const juce::dsp::ProcessSpec& spec)
        {
            sampleRate = spec.sampleRate;
            reset();
        }

        void reset() { states = {}; }

        void setCutoffFrequency(double hz)
        {
            g = static_cast<Sample>(std::tan(juce::MathConstants<double>::pi * hz / sampleRate));
            update();
        }

        void setQ(double newQ)
        {
            q = static_cast<Sample>(newQ);
            update();
        }

        Sample processSample(int channel, Sample x)
        {
            auto& [s1, s2] = states[static_cast<std::size_t>(channel)];
            const Sample high = h * (x - s1 * (g + damping) - s2);
            const Sample band = g * high + s1;
            const Sample low = g * band + s2;
            s1 = boundedState(softClip(g * high + band, ceiling)); // §7: resonance loop saturation
            s2 = boundedState(softClip(g * band + low, ceiling)); // §7: resonance loop saturation
            return damping * band; // unity gain at the centre frequency
        }

    private:
        void update()
        {
            damping = Sample(1) / q;
            h = Sample(1) / (Sample(1) + damping * g + g * g);
            // A 0 dB sine drives the states up to Q * sqrt(1 + g^2); that is where saturation starts.
            ceiling = Sample(4.0 / 3.0) * std::max(Sample(1), q) * std::sqrt(Sample(1) + g * g);
        }

        double sampleRate = 44100.0;
        Sample g { 0 }, q { 1 }, damping { 1 }, h { 1 }, ceiling { 1 };
        std::array<std::array<Sample, 2>, 2> states {};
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
        return std::clamp(milliseconds * 0.001 * sampleRate, 4.0, maxDelay);
    }

    // Constant-time for the long delay line: a few zeros cover the interpolator, and readDelay()
    // treats everything older as silence, so the audio thread never clears megabytes of history.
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
        colorFilter.reset();
    }

    // Read-before-write, so a delay of d returns the input from exactly d samples ago.
    Sample readDelay(int channel, double mod)
    {
        const auto& head = heads[static_cast<std::size_t>(channel)];
        const double modNow = std::clamp(mod, -0.45 * head.current, 0.45 * head.current);
        const auto read = [this, channel, modNow](double base, bool advance)
        {
            const double position = std::clamp(base + modNow, 2.0, maxDelay);
            const Sample echo = delay.popSample(channel, static_cast<Sample>(position), advance);
            return position <= recorded ? echo : Sample(0);
        };

        if (! head.fade.isSmoothing())
            return read(head.current, true);

        const Sample a = read(head.from, false);
        const Sample b = read(head.to, true);
        return a + static_cast<Sample>(head.fade.getCurrentValue()) * (b - a);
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
            // §7: saturating the stored state can only remove energy, so a stage is never louder than
            // its input. The ceiling of 2 leaves room for the build-up an all-pass needs internally.
            stage.pushSample(channel, softClip(u, Sample(2)));
            v = delayed + diffusionCoeff * u;
        }
        return x + amount * (v - x);
    }

    // Crossfades when the Drive type switches, so the change does not click.
    Sample shapeWithFade(Sample x, Sample d, Sample fade) const
    {
        const Sample shaped = driveShape(x, d, driveType);
        if (fade >= Sample(1))
            return shaped;
        const Sample previous = driveShape(x, d, previousType);
        return previous + fade * (shaped - previous);
    }

    Sample driveShape(Sample x, Sample d, int type) const
    {
        if (d <= Sample(0))
            return x;

        switch (type)
        {
            case static_cast<int>(DriveType::Overdrive):
            {
                const Sample g = Sample(1.5) + Sample(6.5) * d;
                return (Sample(1) - d) * x + d * std::tanh(g * x); // §7: explicit Drive control
            }
            case static_cast<int>(DriveType::Distortion):
            {
                const Sample g = Sample(3.0) + Sample(12.0) * d;
                return (Sample(1) - d) * x + d * std::tanh(g * x); // §7: explicit Drive control
            }
            case static_cast<int>(DriveType::Tube):
            {
                const Sample g = Sample(1.5) + Sample(5.0) * d;
                const Sample biased = x + Sample(0.35) * d * x * std::abs(x);
                return (Sample(1) - d) * x + d * std::tanh(g * biased); // §7: explicit Drive control
            }
            case static_cast<int>(DriveType::Limiter):
            default:
            {
                const Sample knee = Sample(1.4) - Sample(1.25) * d;
                const Sample a = std::abs(x);
                if (a <= knee) return x;
                const Sample ceiling = Sample(1.5);
                const Sample shaped = knee + (ceiling - knee)
                    * std::tanh((a - knee) / (ceiling - knee)); // §7: explicit Drive control (LIM type)
                return x < Sample(0) ? -shaped : shaped;
            }
        }
    }

    // §7: the soft-clipper inside every feedback loop: echo, ping-pong, all diffusion stages and the
    // filter resonance. Linear up to 75 % of the ceiling, never above it.
    static Sample softClip(Sample v, Sample ceiling = Sample(1)) noexcept
    {
        const Sample knee = Sample(0.75) * ceiling;
        const Sample a = std::abs(v);
        if (a <= knee) return v;
        const Sample shaped = knee + (ceiling - knee)
            * std::tanh((a - knee) / (ceiling - knee)); // §7: feedback-loop saturation only
        return v < Sample(0) ? -shaped : shaped;
    }

    // §7: blowup check for recursive state (bitwise, so it survives /fp:fast); never clips audio.
    template <typename Value>
    static bool isSafeState(Value state) noexcept
    {
        return isFiniteValue(state) && state >= Value(-100) && state <= Value(100);
    }

    static Sample boundedState(Sample state) noexcept
    {
        return isSafeState(state) ? state : Sample(0);
    }

    // §7: runs one step of a recursive filter or envelope and resets it if its state blew up.
    template <typename Filter, typename Value>
    static Value guardedStep(Filter& filter, int channel, Value x)
    {
        const Value state = filter.processSample(channel, x);
        if (isSafeState(state))
            return state;
        filter.reset();
        return Value(0);
    }

    // §7: Q <= 8 and cutoff <= 0.45 * sampleRate keep the filter below self-oscillation.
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

    juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> delay;
    std::array<DelayHead, 2> heads;

    std::array<juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Linear>, 4> diffusers;
    Sample diffusionCoeff { 0 };
    bool wasDiffusing = false;

    ResonantBandpass colorFilter;

    juce::dsp::BallisticsFilter<double> envelope, duckEnvelope;
    juce::dsp::FirstOrderTPTFilter<double> rollLate, rollMix, duckGain, wobbleFilter;
    std::array<juce::dsp::Oscillator<double>, 2> lfo;
    juce::Random noise { 0x5EC0FFEE };

    juce::SmoothedValue<double> timeMs, offsetMs, env, wobble, lfoAmount, spread, reso;
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Multiplicative> cutoffHz;
    juce::SmoothedValue<Sample> feedback, feedbackOffset, pan, pingPong, drive, dryWet, diffusionAmount, gate, tail, typeFade;
};

} // namespace echo_echo
