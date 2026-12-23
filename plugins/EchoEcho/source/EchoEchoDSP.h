#pragma once


#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace echo_echo
{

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
    const double n = std::isfinite(static_cast<double>(normalised))
        ? std::clamp(static_cast<double>(normalised), 0.0, 1.0) : 0.0;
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
    void prepare(double newSampleRate, int /*maxBlockSize*/)
    {

        sampleRate = std::isfinite(newSampleRate)
            ? std::clamp(newSampleRate, 8000.0, 384000.0)
            : 44100.0;


        constexpr double maxSyncedDelaySeconds =
            2.0 * kDivisionFractions.back() * 240.0 / kMinimumSyncBpm + 0.1;
        bufferSize = static_cast<int>(std::ceil(sampleRate * maxSyncedDelaySeconds)) + 64;
        for (int c = 0; c < 2; ++c)
        {
            delayBuffer[static_cast<std::size_t>(c)].assign(
                static_cast<std::size_t>(bufferSize), Sample(0));
            for (std::size_t i = 0; i < 4; ++i)
                allpassBuffer[static_cast<std::size_t>(c)][i].assign(
                    static_cast<std::size_t>(static_cast<int>(std::ceil(sampleRate * 0.05)) + 8), Sample(0));
        }

        const auto onePole = [this](double tauSeconds) noexcept
        {
            return static_cast<Sample>(1.0 - std::exp(-1.0 / (tauSeconds * sampleRate)));
        };

        ctrlCoeff = onePole(0.020);     
        gateCoeff = onePole(0.003);     
        fastCoeff = onePole(0.040);    
        lateCoeff = onePole(0.250);    
        mixCoeff  = onePole(0.030);     
        glideCoeff = onePole(0.060);   
        duckSmoothCoeff = onePole(0.040);
        envAttackCoeff = onePole(0.003);
        envReleaseCoeff = onePole(0.150);
        duckAttackCoeff = onePole(0.004);
        duckReleaseCoeff = onePole(0.250);
        wobbleCoeff = static_cast<Sample>(1.0 - std::exp(-2.0 * 3.14159265358979323846 * 2.5 / sampleRate));
        crossfadeCoeff = static_cast<Sample>(1.0 / (0.008 * sampleRate)); 
        reset();
    }

    void reset()
    {
        for (auto& buf : delayBuffer)
            std::fill(buf.begin(), buf.end(), Sample(0));
        for (auto& channel : allpassBuffer)
            for (auto& stage : channel)
                std::fill(stage.begin(), stage.end(), Sample(0));

        writePos = 0;
        filterState = {};
        allpassIndex = {};
        diffusionLengths = { 0, 0, 0, 0 };
        lastSpreadForLengths = Sample(-1);

        currentDelayL = static_cast<Sample>(0.25 * sampleRate);
        currentDelayR = currentDelayL;
        xfadeFromL = xfadeToL = currentDelayL;
        xfadeFromR = xfadeToR = currentDelayR;
        xfadePosL = xfadePosR = Sample(1);

        smoothedTimeMs = Sample(250);
        smoothedOffsetMs = Sample(0);
        smoothedFeedback = Sample(0.5);
        smoothedFeedbackOffsetR = Sample(0);
        smoothedDrive = Sample(0);
        smoothedFreqHz = Sample(2000);
        smoothedReso = Sample(0);
        smoothedDryWet = Sample(0.5);
        smoothedPan = Sample(0);
        smoothedLfoRateHz = Sample(1);
        smoothedInputGain = Sample(1);
        smoothedRollFast = Sample(0);
        smoothedRollLate = Sample(0);
        smoothedInternalMix = Sample(0);
        smoothedDuckGain = Sample(1);

        envFollow = Sample(0);
        duckEnv = Sample(0);
        wobbleStateA = Sample(0);
        wobbleStateB = Sample(0);
        lfoPhase = 0.0;
        noiseState = 0x5EC0FFEEu;

        coefCounter = 0;
        updateFilterCoefficients();
    }

    void process(const Params& params, const Sample* inL, const Sample* inR,
                 Sample* outL, Sample* outR, int numSamples)
    {
        if (numSamples <= 0 || bufferSize < 64 || inL == nullptr || inR == nullptr
            || outL == nullptr || outR == nullptr)
            return;

        const Params p = sanitizeParams(params);
        const Sample rollLateTimeMs = std::clamp(smoothedTimeMs, Sample(40), Sample(2000));
        lateCoeff = static_cast<Sample>(1.0 - std::exp(
            -1.0 / (static_cast<double>(rollLateTimeMs) * 0.001 * sampleRate)));

        const bool rollMode = p.mode == static_cast<int>(Mode::Roll);
        const bool triggeredMode = p.mode == static_cast<int>(Mode::Triggered);
        const bool pingPong = p.pingPong;

        const double twoPi = 6.28318530717958647692;
        const Sample modDepthLfo = static_cast<Sample>(0.004 * sampleRate);
        const Sample modDepthWobble = static_cast<Sample>(0.004 * sampleRate);
        const Sample modDepthEnv = static_cast<Sample>(0.010 * sampleRate);
        const Sample maxDelay = static_cast<Sample>(bufferSize - 8);

        if (p.diffusionOn && p.diffusionSpread != lastSpreadForLengths)
        {
      
            const double scale = 0.35 + 1.30 * static_cast<double>(p.diffusionSpread);
            constexpr std::array<double, 4> baseSeconds {{ 0.007, 0.011, 0.017, 0.023 }};
            for (std::size_t i = 0; i < 4; ++i)
                diffusionLengths[i] = std::max(2, static_cast<int>(
                    std::round(baseSeconds[i] * scale * sampleRate)));
            lastSpreadForLengths = p.diffusionSpread;
        }

        for (int n = 0; n < numSamples; ++n)
        {
            const Sample xL = sanitizeSample(inL[n]);
            const Sample xR = sanitizeSample(inR[n]);

     
            smoothedTimeMs += ctrlCoeff * (static_cast<Sample>(p.timeMs) - smoothedTimeMs);
            smoothedOffsetMs += ctrlCoeff * (static_cast<Sample>(p.offsetMs) - smoothedOffsetMs);
            smoothedDrive += ctrlCoeff * (static_cast<Sample>(p.drive) - smoothedDrive);
            smoothedFreqHz += ctrlCoeff * (static_cast<Sample>(p.filterFreqHz) - smoothedFreqHz);
            smoothedReso += ctrlCoeff * (static_cast<Sample>(p.filterReso) - smoothedReso);
            smoothedDryWet += ctrlCoeff * (static_cast<Sample>(p.dryWet) - smoothedDryWet);
            smoothedPan += ctrlCoeff * (static_cast<Sample>(p.pan) - smoothedPan);
            smoothedLfoRateHz += ctrlCoeff * (static_cast<Sample>(p.lfoRateHz) - smoothedLfoRateHz);
            smoothedFeedbackOffsetR += ctrlCoeff * (static_cast<Sample>(p.feedbackOffsetR) - smoothedFeedbackOffsetR);


            smoothedRollFast += fastCoeff * (static_cast<Sample>(p.roll) - smoothedRollFast);
            smoothedRollLate += lateCoeff * (static_cast<Sample>(p.roll) - smoothedRollLate);
            const Sample fbTarget = rollMode
                ? std::max(static_cast<Sample>(p.feedback), smoothedRollFast)
                : static_cast<Sample>(p.feedback);
            smoothedFeedback += ctrlCoeff * (fbTarget - smoothedFeedback);

            Sample gateTarget;
            if (triggeredMode)
                gateTarget = p.trig ? Sample(1) : Sample(0);
            else if (rollMode)
                gateTarget = smoothedRollLate < Sample(0.63) ? Sample(1) : Sample(0);
            else
                gateTarget = Sample(1);
            smoothedInputGain += gateCoeff * (gateTarget - smoothedInputGain);
            Sample mixTarget = Sample(0);
            if (rollMode)
                mixTarget = std::clamp((smoothedRollLate - Sample(0.35)) / Sample(0.65),
                                       Sample(0), Sample(1));
            smoothedInternalMix += mixCoeff * (mixTarget - smoothedInternalMix);

            const Sample envIn = std::max(std::abs(xL), std::abs(xR));
            envFollow += (envIn > envFollow ? envAttackCoeff : envReleaseCoeff) * (envIn - envFollow);

            const Sample noise = nextNoiseSample();
            wobbleStateA = saturateState(wobbleStateA + wobbleCoeff * (noise - wobbleStateA));
            wobbleStateB = saturateState(wobbleStateB + wobbleCoeff * (wobbleStateA - wobbleStateB));

            lfoPhase += static_cast<double>(smoothedLfoRateHz) * twoPi / sampleRate;
            if (lfoPhase >= twoPi) lfoPhase -= twoPi;
            const Sample lfoL = static_cast<Sample>(std::sin(lfoPhase));
            const Sample lfoR = static_cast<Sample>(std::sin(lfoPhase + 1.57079632679489661923));

            const Sample targetL = std::clamp(
                static_cast<Sample>(smoothedTimeMs * Sample(0.001) * Sample(sampleRate)),
                Sample(4), maxDelay);
            const Sample targetR = std::clamp(
                static_cast<Sample>((smoothedTimeMs + smoothedOffsetMs) * Sample(0.001) * Sample(sampleRate)),
                Sample(4), maxDelay);

            updateDelayHead(p.keepPitch, currentDelayL, xfadeFromL, xfadeToL, xfadePosL, targetL);
            updateDelayHead(p.keepPitch, currentDelayR, xfadeFromR, xfadeToR, xfadePosR, targetR);

            Sample modL = modDepthEnv * static_cast<Sample>(p.env) * envFollow
                       + modDepthWobble * static_cast<Sample>(p.wobble) * wobbleStateB
                       + modDepthLfo * static_cast<Sample>(p.lfoAmount) * lfoL;
            Sample modR = modDepthEnv * static_cast<Sample>(p.env) * envFollow
                       + modDepthWobble * static_cast<Sample>(p.wobble) * wobbleStateB
                       + modDepthLfo * static_cast<Sample>(p.lfoAmount) * lfoR;
            modL = std::clamp(modL, -Sample(0.45) * currentDelayL, Sample(0.45) * currentDelayL);
            modR = std::clamp(modR, -Sample(0.45) * currentDelayR, Sample(0.45) * currentDelayR);

     
            const Sample readL = readTap(0, currentDelayL, xfadeFromL, xfadeToL, xfadePosL, modL);
            const Sample readR = readTap(1, currentDelayR, xfadeFromR, xfadeToR, xfadePosR, modR);

            Sample tapL = readL;
            Sample tapR = readR;
            if (p.diffusionOn)
            {
                tapL = diffuse(0, readL, p.diffusionAmount, p.diffusionSpread);
                tapR = diffuse(1, readR, p.diffusionAmount, p.diffusionSpread);
            }


            if (++coefCounter >= 8)
            {
                coefCounter = 0;
                updateFilterCoefficients();
            }
            const Sample colorL = bandpass(0, driveShape(tapL, smoothedDrive, p.driveType));
            const Sample colorR = bandpass(1, driveShape(tapR, smoothedDrive, p.driveType));

            const Sample fb = smoothedFeedback;
            const Sample fbFromL = colorL * fb;
            const Sample fbFromR = colorR * (fb + smoothedFeedbackOffsetR);

            const Sample intoL = feedbackClip(pingPong ? fbFromR : fbFromL);
            const Sample intoR = feedbackClip(pingPong ? fbFromL : fbFromR);

            const Sample panNow = smoothedPan;
            Sample injL;
            Sample injR;
            if (pingPong)
            {
                const Sample mono = (xL + xR) * Sample(0.5);
                injL = mono * ((Sample(1) - panNow) * Sample(0.5));
                injR = mono * ((Sample(1) + panNow) * Sample(0.5));
            }
            else
            {
                injL = xL;
                injR = xR;
            }
            injL *= smoothedInputGain;
            injR *= smoothedInputGain;

            delayBuffer[0][static_cast<std::size_t>(writePos)] = sanitizeSample(injL + intoL);
            delayBuffer[1][static_cast<std::size_t>(writePos)] = sanitizeSample(injR + intoR);
            if (++writePos >= bufferSize) writePos = 0;

   
            duckEnv += (envIn > duckEnv ? duckAttackCoeff : duckReleaseCoeff) * (envIn - duckEnv);
            const Sample duckTarget = Sample(1) - static_cast<Sample>(p.ducking)
                * std::clamp(duckEnv * Sample(2), Sample(0), Sample(1));
            smoothedDuckGain += duckSmoothCoeff * (duckTarget - smoothedDuckGain);


            const Sample wetL = rollMode
                ? (Sample(1) - smoothedInternalMix) * xL + smoothedInternalMix * colorL
                : colorL;
            const Sample wetR = rollMode
                ? (Sample(1) - smoothedInternalMix) * xR + smoothedInternalMix * colorR
                : colorR;

            Sample balanceL = Sample(1);
            Sample balanceR = Sample(1);
            if (! pingPong)
            {
                balanceL = panNow <= Sample(0) ? Sample(1) : (Sample(1) - panNow);
                balanceR = panNow >= Sample(0) ? Sample(1) : (Sample(1) + panNow);
            }

            const Sample dw = smoothedDryWet;
            outL[n] = xL * (Sample(1) - dw) + wetL * balanceL * smoothedDuckGain * dw;
            outR[n] = xR * (Sample(1) - dw) + wetR * balanceR * smoothedDuckGain * dw;
        }
    }

private:
    static constexpr double kMinResonance = 0.7071067811865476;
    static constexpr double kMaxResonance = 8.0;

    static Sample sanitizeSample(Sample v) noexcept
    {
        if (v >= Sample(-4) && v <= Sample(4)) return v;
        if (v > Sample(4)) return Sample(4);
        if (v < Sample(-4)) return Sample(-4);
        return Sample(0); 
    }

    static double sanitizeDouble(double v, double lo, double hi, double fallback) noexcept
    {
        return (v >= lo && v <= hi) ? v : fallback;
    }

    static Params sanitizeParams(const Params& in) noexcept
    {
        Params p = in;
        p.mode = std::clamp(p.mode, 0, 2);
        p.driveType = std::clamp(p.driveType, 0, 3);
        p.timeMs = sanitizeDouble(p.timeMs, 1.0, 6000.0, 250.0);
        p.offsetMs = sanitizeDouble(p.offsetMs, 0.0, 6000.0, 0.0);
        p.roll = std::isfinite(static_cast<double>(p.roll)) ? std::clamp(p.roll, 0.0f, 1.0f) : 0.0f;
        p.pan = std::isfinite(static_cast<double>(p.pan)) ? std::clamp(p.pan, -1.0f, 1.0f) : 0.0f;
        p.feedback = std::isfinite(static_cast<double>(p.feedback)) ? std::clamp(p.feedback, 0.0f, 2.0f) : 0.5f;
        p.feedbackOffsetR = std::isfinite(static_cast<double>(p.feedbackOffsetR))
            ? std::clamp(p.feedbackOffsetR, -1.0f, 1.0f) : 0.0f;
        p.diffusionSpread = std::isfinite(static_cast<double>(p.diffusionSpread))
            ? std::clamp(p.diffusionSpread, 0.0f, 1.0f) : 0.5f;
        p.diffusionAmount = std::isfinite(static_cast<double>(p.diffusionAmount))
            ? std::clamp(p.diffusionAmount, 0.0f, 1.0f) : 0.5f;
        p.drive = std::isfinite(static_cast<double>(p.drive)) ? std::clamp(p.drive, 0.0f, 1.0f) : 0.0f;
        p.filterFreqHz = std::isfinite(static_cast<double>(p.filterFreqHz))
            ? std::clamp(p.filterFreqHz, 20.0f, 20000.0f) : 2000.0f;
        p.filterReso = std::isfinite(static_cast<double>(p.filterReso))
            ? std::clamp(p.filterReso, 0.0f, 1.0f) : 0.0f;
        p.env = std::isfinite(static_cast<double>(p.env)) ? std::clamp(p.env, -1.0f, 1.0f) : 0.0f;
        p.wobble = std::isfinite(static_cast<double>(p.wobble)) ? std::clamp(p.wobble, 0.0f, 1.0f) : 0.0f;
        p.lfoRateHz = std::isfinite(static_cast<double>(p.lfoRateHz))
            ? std::clamp(p.lfoRateHz, 0.02f, 20.0f) : 1.0f;
        p.lfoAmount = std::isfinite(static_cast<double>(p.lfoAmount))
            ? std::clamp(p.lfoAmount, 0.0f, 1.0f) : 0.0f;
        p.dryWet = std::isfinite(static_cast<double>(p.dryWet)) ? std::clamp(p.dryWet, 0.0f, 1.0f) : 0.5f;
        p.ducking = std::isfinite(static_cast<double>(p.ducking)) ? std::clamp(p.ducking, 0.0f, 1.0f) : 0.0f;
        return p;
    }

    void updateDelayHead(bool keepPitch, Sample& current, Sample& from, Sample& to,
                         Sample& position, Sample target)
    {
        if (keepPitch)
        {
            if (position >= Sample(1))
            {
                if (std::abs(target - current) > Sample(0.5))
                {
                    from = current;
                    to = target;
                    position = Sample(0);
                }
                else
                {
                    current = target;
                }
            }
            else
            {
                position += crossfadeCoeff;
                if (position >= Sample(1))
                {
                    position = Sample(1);
                    current = to;
                }
            }
        }
        else
        {
            if (position < Sample(1))
            {
                current = to; 
                position = Sample(1);
            }
            current += glideCoeff * (target - current);
        }
    }

    Sample readTap(int channel, Sample current, Sample from, Sample to,
                   Sample position, Sample mod) const
    {
        if (position < Sample(1))
        {
            const Sample a = readAt(channel, from + mod);
            const Sample b = readAt(channel, to + mod);
            return a + (b - a) * position;
        }
        return readAt(channel, current + mod);
    }

    Sample readAt(int channel, Sample delay) const
    {
        const Sample maxD = static_cast<Sample>(bufferSize - 4);
        const Sample d = std::clamp(delay, Sample(2), maxD);
        double idx = static_cast<double>(writePos) - static_cast<double>(d);
        if (idx < 0.0) idx += static_cast<double>(bufferSize);
        const int i1 = static_cast<int>(idx);
        const Sample frac = static_cast<Sample>(idx - static_cast<double>(i1));

        const auto& buf = delayBuffer[static_cast<std::size_t>(channel)];
        auto wrap = [this](int i) noexcept
        {
            if (i >= bufferSize) return i - bufferSize;
            if (i < 0) return i + bufferSize;
            return i;
        };
        const Sample y0 = buf[static_cast<std::size_t>(wrap(i1 + 1))];
        const Sample y1 = buf[static_cast<std::size_t>(wrap(i1))];
        const Sample y2 = buf[static_cast<std::size_t>(wrap(i1 - 1))];
        const Sample y3 = buf[static_cast<std::size_t>(wrap(i1 - 2))];

        const Sample c1 = Sample(0.5) * (y2 - y0);
        const Sample c2 = y0 - Sample(2.5) * y1 + Sample(2.0) * y2 - Sample(0.5) * y3;
        const Sample c3 = Sample(0.5) * (y3 - y0) + Sample(1.5) * (y1 - y2);
        return ((c3 * frac + c2) * frac + c1) * frac + y1;
    }

    Sample diffuse(int channel, Sample x, Sample amount, Sample spread)
    {
        Sample v = x;
        const std::size_t ch = static_cast<std::size_t>(channel);
        const Sample g = static_cast<Sample>(0.55 + 0.30 * static_cast<double>(spread));
        for (std::size_t i = 0; i < 4; ++i)
        {
            const int len = std::max(2, std::min(diffusionLengths[i],
                static_cast<int>(allpassBuffer[ch][i].size()) - 1));
            int& idx = allpassIndex[ch][i];
            auto& buf = allpassBuffer[ch][i];
            const std::size_t pos = static_cast<std::size_t>(idx);
            const Sample delayed = buf[pos];
            const Sample u = v - g * delayed;
            buf[pos] = u;
            v = delayed + g * u;
            if (++idx >= len) idx = 0;
        }
        return x + amount * (v - x);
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
                return (Sample(1) - d) * x + d * std::tanh(g * x);
            }
            case static_cast<int>(DriveType::Distortion):
            {
                const Sample g = Sample(3.0) + Sample(12.0) * d;
                return (Sample(1) - d) * x + d * std::tanh(g * x);
            }
            case static_cast<int>(DriveType::Tube):
            {
                const Sample g = Sample(1.5) + Sample(5.0) * d;
                const Sample biased = x + Sample(0.35) * d * x * std::abs(x);
                return (Sample(1) - d) * x + d * std::tanh(g * biased);
            }
            case static_cast<int>(DriveType::Limiter):
            default:
            {

                const Sample knee = Sample(1.4) - Sample(1.25) * d;
                const Sample a = std::abs(x);
                if (a <= knee) return x;
                const Sample ceiling = Sample(1.5);
                const Sample shaped = knee + (ceiling - knee)
                    * std::tanh((a - knee) / std::max(ceiling - knee, Sample(0.01)));
                return x < Sample(0) ? -shaped : shaped;
            }
        }
    }

    static Sample saturateState(Sample v) noexcept
    {
        const Sample a = std::abs(v);
        if (a <= Sample(3)) return v;
        const Sample excess = a - Sample(3);
        const Sample bounded = Sample(3) + excess / (Sample(1) + excess);
        return v < Sample(0) ? -bounded : bounded;
    }

    static Sample feedbackClip(Sample v) noexcept
    {
        const Sample a = std::abs(v);
        if (a <= Sample(1.5)) return v;
        const Sample shaped = Sample(1.5) + Sample(0.5)
            * std::tanh((a - Sample(1.5)) / Sample(0.5));
        return v < Sample(0) ? -shaped : shaped;
    }

    Sample bandpass(int channel, Sample x)
    {
        const std::size_t ch = static_cast<std::size_t>(channel);
        const Sample v3 = x - filterState[ch][1];
        const Sample v1 = bpA1 * filterState[ch][0] + bpA2 * v3;
        const Sample v2 = filterState[ch][1] + bpA2 * filterState[ch][0] + bpA3 * v3;
        Sample s1 = Sample(2) * v1 - filterState[ch][0];
        Sample s2 = Sample(2) * v2 - filterState[ch][1];
        if (!(s1 >= -100.0 && s1 <= 100.0)) s1 = Sample(0);
        if (!(s2 >= -100.0 && s2 <= 100.0)) s2 = Sample(0);
        filterState[ch][0] = saturateState(s1);
        filterState[ch][1] = saturateState(s2);
        return v1 * bpScale;
    }

    void updateFilterCoefficients()
    {
        const double fc = std::clamp(static_cast<double>(smoothedFreqHz),
                                     20.0, sampleRate * 0.45);
        const double resoNorm = std::clamp(static_cast<double>(smoothedReso), 0.0, 1.0);
        const double q = kMinResonance * std::pow(kMaxResonance / kMinResonance, resoNorm);
        const double g = std::tan(3.14159265358979323846 * fc / sampleRate);
        const double k = 1.0 / q;
        const double a1 = 1.0 / (1.0 + g * (g + k));
        bpA1 = static_cast<Sample>(a1);
        bpA2 = static_cast<Sample>(g * a1);
        bpA3 = static_cast<Sample>(g * g * a1);
        bpScale = static_cast<Sample>(k);
    }

    Sample nextNoiseSample() noexcept
    {
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        const double norm = static_cast<double>(noiseState & 0xFFFFu) / 32768.0 - 1.0;
        return static_cast<Sample>(norm);
    }

    double sampleRate = 44100.0;
    int bufferSize = 0;
    int writePos = 0;

    std::array<std::vector<Sample>, 2> delayBuffer;

    std::array<std::array<Sample, 2>, 2> filterState {};
    Sample bpA1 { 1 }, bpA2 { 0 }, bpA3 { 0 }, bpScale { 1 };
    int coefCounter = 0;

    std::array<std::array<std::vector<Sample>, 4>, 2> allpassBuffer;
    std::array<std::array<int, 4>, 2> allpassIndex {};
    std::array<int, 4> diffusionLengths { 0, 0, 0, 0 };
    Sample lastSpreadForLengths { Sample(-1) };

    Sample currentDelayL { 0 }, currentDelayR { 0 };
    Sample xfadeFromL { 0 }, xfadeToL { 0 }, xfadePosL { 1 };
    Sample xfadeFromR { 0 }, xfadeToR { 0 }, xfadePosR { 1 };

    Sample smoothedTimeMs { 250 }, smoothedOffsetMs { 0 };
    Sample smoothedFeedback { 0.5 }, smoothedFeedbackOffsetR { 0 };
    Sample smoothedDrive { 0 }, smoothedFreqHz { 2000 }, smoothedReso { 0 };
    Sample smoothedDryWet { 0.5 }, smoothedPan { 0 }, smoothedLfoRateHz { 1 };
    Sample smoothedInputGain { 1 }, smoothedRollFast { 0 }, smoothedRollLate { 0 };
    Sample smoothedInternalMix { 0 }, smoothedDuckGain { 1 };

    Sample envFollow { 0 }, duckEnv { 0 };
    Sample wobbleStateA { 0 }, wobbleStateB { 0 };
    double lfoPhase = 0.0;
    unsigned int noiseState = 0x5EC0FFEEu;

    Sample ctrlCoeff { 0.001 }, gateCoeff { 0.01 }, fastCoeff { 0.005 };
    Sample lateCoeff { 0.001 }, mixCoeff { 0.005 }, glideCoeff { 0.002 };
    Sample duckSmoothCoeff { 0.005 }, envAttackCoeff { 0.01 }, envReleaseCoeff { 0.001 };
    Sample duckAttackCoeff { 0.01 }, duckReleaseCoeff { 0.001 }, wobbleCoeff { 0.001 };
    Sample crossfadeCoeff { 0.001 };
};

} // namespace echo_echo
