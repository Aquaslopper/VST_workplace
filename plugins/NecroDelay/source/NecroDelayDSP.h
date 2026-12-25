#pragma once

#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace necro
{
// Shared numbers for the engine and the parameter record (DESIGN.md).
constexpr int kMaxChannels = 2;
constexpr int kMaxSpineTaps = 8;
constexpr double kMaxTimeMs = 2000.0;
constexpr double kPulseSwing = 0.06;      // Pulse 100 % moves the time by ±6 %
constexpr double kPulseRateHz = 0.4;
constexpr double kWarpBias = 0.2;         // asymmetric bias at Warp 100 %
constexpr double kLoopCeiling = 0.5;      // soft-clip ceiling, -6 dBFS
constexpr double kLoopDcCutoffHz = 15.0;
constexpr double kGlideCutoffHz = 20.0;
constexpr double kSpineRatio = 0.7;
constexpr double kSpineFadeSeconds = 0.01;
constexpr double kControlRampSeconds = 0.05;
constexpr double kBiteRampSeconds = 0.02;
constexpr double kBiteMinHz = 400.0;
constexpr double kBiteMaxHz = 18000.0;
constexpr double kNyquistLimit = 0.45;
constexpr double kFilterStateLimit = 4.0;
constexpr double kOutputLimit = 2.0;      // +6 dBFS hard guard (AGENTS.md §7)
constexpr double kSanityLimit = 100.0;

struct Controls
{
    double timeMs = 350.0;
    double feedbackPercent = 45.0;
    double biteHz = 6000.0;
    double warpPercent = 0.0;
    int spineCount = 3;
    double pulsePercent = 0.0;
    double mixPercent = 100.0;
};

// Keeps a value that is NaN or far outside the legal range from reaching the
// loop. Written as a positive-form comparison so it survives /fp:fast.
template <typename Sample>
inline Sample sanitise (Sample value)
{
    return (value >= static_cast<Sample> (-kSanityLimit) && value <= static_cast<Sample> (kSanityLimit))
               ? value
               : static_cast<Sample> (0);
}

template <typename Sample>
class Engine
{
public:
    using Line = juce::dsp::DelayLine<Sample, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd>;

    void prepare (double newSampleRate, int maximumBlockSize, const Controls& initial)
    {
        sampleRate = newSampleRate;

        const int maxDelaySamples = static_cast<int> (std::ceil (kMaxTimeMs * (1.0 + kPulseSwing) * 0.001 * sampleRate)) + 16;
        line.setMaximumDelayInSamples (maxDelaySamples);
        maxDelay = static_cast<double> (maxDelaySamples - 8);

        const juce::dsp::ProcessSpec spec { sampleRate, static_cast<juce::uint32> (maximumBlockSize), kMaxChannels };
        line.prepare (spec);
        line.reset();

        dcBlocker.prepare (spec);
        dcBlocker.setType (juce::dsp::FirstOrderTPTFilterType::highpass);
        dcBlocker.setCutoffFrequency (static_cast<Sample> (kLoopDcCutoffHz));
        dcBlocker.reset();

        bandLimit.prepare (spec);
        bandLimit.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
        bandLimit.setResonance (static_cast<Sample> (1.0 / std::sqrt (2.0)));
        bandLimit.reset();

        glideCoefficient = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * kGlideCutoffHz / sampleRate);
        spineCoefficient = 1.0 - std::exp (-1.0 / (kSpineFadeSeconds * sampleRate));
        pulseStepCos = std::cos (2.0 * juce::MathConstants<double>::pi * kPulseRateHz / sampleRate);
        pulseStepSin = std::sin (2.0 * juce::MathConstants<double>::pi * kPulseRateHz / sampleRate);
        pulseCos = 1.0;
        pulseSin = 0.0;

        double weightSum = 0.0;
        for (int tap = 0; tap < kMaxSpineTaps; ++tap)
        {
            spineWeight[static_cast<size_t> (tap)] = std::pow (kSpineRatio, tap + 1);
            weightSum += spineWeight[static_cast<size_t> (tap)];
        }
        // Full spine peaks at half the level of the input it echoes.
        for (auto& weight : spineWeight)
            weight *= 0.5 / weightSum;

        feedbackSmooth.reset (sampleRate, kControlRampSeconds);
        warpSmooth.reset (sampleRate, kControlRampSeconds);
        pulseSmooth.reset (sampleRate, kControlRampSeconds);
        mixSmooth.reset (sampleRate, kControlRampSeconds);
        biteLogSmooth.reset (sampleRate, kBiteRampSeconds);

        setControls (initial);

        feedbackSmooth.setCurrentAndTargetValue (targetFeedback());
        warpSmooth.setCurrentAndTargetValue (targetWarp());
        pulseSmooth.setCurrentAndTargetValue (targetPulse());
        mixSmooth.setCurrentAndTargetValue (targetMix());
        biteLogSmooth.setCurrentAndTargetValue (targetBiteLog());
        glideSamples = baseDelaySamples;

        for (int tap = 0; tap < kMaxSpineTaps; ++tap)
        {
            const auto index = static_cast<size_t> (tap);
            spineTarget[index] = (tap < initial.spineCount) ? 1.0 : 0.0;
            spineFade[index] = spineTarget[index];
        }
    }

    // Called once per block; the per-sample path only advances the ramps.
    void setControls (const Controls& controls)
    {
        baseDelaySamples = juce::jlimit (1.0, kMaxTimeMs, controls.timeMs) * 0.001 * sampleRate;
        feedbackPercent = juce::jlimit (0.0, 100.0, controls.feedbackPercent);
        warpPercent = juce::jlimit (0.0, 100.0, controls.warpPercent);
        pulsePercent = juce::jlimit (0.0, 100.0, controls.pulsePercent);
        mixPercent = juce::jlimit (0.0, 100.0, controls.mixPercent);
        biteHz = juce::jlimit (kBiteMinHz, kBiteMaxHz, controls.biteHz);

        feedbackSmooth.setTargetValue (targetFeedback());
        warpSmooth.setTargetValue (targetWarp());
        pulseSmooth.setTargetValue (targetPulse());
        mixSmooth.setTargetValue (targetMix());
        biteLogSmooth.setTargetValue (targetBiteLog());

        const int count = juce::jlimit (0, kMaxSpineTaps, controls.spineCount);
        for (int tap = 0; tap < kMaxSpineTaps; ++tap)
            spineTarget[static_cast<size_t> (tap)] = (tap < count) ? 1.0 : 0.0;
    }

    void process (Sample* const* channelData, int numChannels, int numSamples)
    {
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const double feedback = feedbackSmooth.getNextValue();
            const double warpBias = kWarpBias * warpSmooth.getNextValue();
            const double pulseDepth = pulseSmooth.getNextValue();
            const double mix = mixSmooth.getNextValue();

            const double biteCutoff = juce::jlimit (kBiteMinHz, kNyquistLimit * sampleRate,
                                                    std::exp2 (biteLogSmooth.getNextValue()));
            bandLimit.setCutoffFrequency (static_cast<Sample> (biteCutoff));

            // Rotating phasor, renormalised each sample so the LFO never drifts.
            const double rotatedCos = pulseCos * pulseStepCos - pulseSin * pulseStepSin;
            const double rotatedSin = pulseSin * pulseStepCos + pulseCos * pulseStepSin;
            const double correction = 0.5 * (3.0 - (rotatedCos * rotatedCos + rotatedSin * rotatedSin));
            pulseCos = rotatedCos * correction;
            pulseSin = rotatedSin * correction;

            const double targetDelay = baseDelaySamples * (1.0 + pulseDepth * kPulseSwing * pulseSin);
            glideSamples += glideCoefficient * (targetDelay - glideSamples);
            const double delay = juce::jlimit (1.0, maxDelay, glideSamples);

            double spineEnergy = 0.0;
            for (int tap = 0; tap < kMaxSpineTaps; ++tap)
            {
                const auto index = static_cast<size_t> (tap);
                spineFade[index] += spineCoefficient * (spineTarget[index] - spineFade[index]);
                spineEnergy += spineFade[index];
                tapDelay[index] = juce::jmax (1.0, delay * static_cast<double> (tap + 1) / kMaxSpineTaps);
            }
            const bool spineOn = spineEnergy > 1.0e-6;

            for (int channel = 0; channel < numChannels; ++channel)
            {
                Sample* data = channelData[channel];
                const Sample input = data[sample];

                // Spine taps read without advancing; the main read below advances once.
                Sample spine = 0;
                if (spineOn)
                {
                    for (int tap = 0; tap < kMaxSpineTaps; ++tap)
                    {
                        const auto index = static_cast<size_t> (tap);
                        const auto weight = static_cast<Sample> (spineFade[index] * spineWeight[index]);
                        spine += weight * line.popSample (channel, static_cast<Sample> (tapDelay[index]), false);
                    }
                }

                const Sample delayed = line.popSample (channel, static_cast<Sample> (delay), true);

                // Canonical loop order (docs/DSP_RULES.md §1): DC block, band-limit, soft-clip the product.
                Sample loop = dcBlocker.processSample (channel, delayed);
                loop = bandLimit.processSample (channel, loop);
                loop = sanitise (loop);
                loop = juce::jlimit (static_cast<Sample> (-kFilterStateLimit), static_cast<Sample> (kFilterStateLimit), loop);

                const double product = static_cast<double> (loop) * feedback + warpBias;
                const double clipped = kLoopCeiling * std::tanh (product / kLoopCeiling);
                line.pushSample (channel, sanitise (input + static_cast<Sample> (clipped)));

                const Sample wet = delayed + spine;
                const Sample output = input * static_cast<Sample> (1.0 - mix) + wet * static_cast<Sample> (mix);
                data[sample] = juce::jlimit (static_cast<Sample> (-kOutputLimit), static_cast<Sample> (kOutputLimit),
                                             sanitise (output));
            }
        }
    }

private:
    double targetFeedback() const { return feedbackPercent * 0.01; }
    double targetWarp() const { return warpPercent * 0.01; }
    double targetPulse() const { return pulsePercent * 0.01; }
    double targetMix() const { return mixPercent * 0.01; }
    double targetBiteLog() const { return std::log2 (biteHz); }

    Line line;
    juce::dsp::FirstOrderTPTFilter<Sample> dcBlocker;
    juce::dsp::StateVariableTPTFilter<Sample> bandLimit;

    juce::SmoothedValue<double> feedbackSmooth, warpSmooth, pulseSmooth, mixSmooth, biteLogSmooth;

    double sampleRate = 44100.0;
    double maxDelay = 0.0;
    double baseDelaySamples = 0.0;
    double glideSamples = 0.0;
    double glideCoefficient = 0.0;
    double spineCoefficient = 0.0;
    double pulseStepCos = 1.0;
    double pulseStepSin = 0.0;
    double pulseCos = 1.0;
    double pulseSin = 0.0;
    double feedbackPercent = 45.0;
    double warpPercent = 0.0;
    double pulsePercent = 0.0;
    double mixPercent = 100.0;
    double biteHz = 6000.0;

    std::array<double, kMaxSpineTaps> spineWeight {};
    std::array<double, kMaxSpineTaps> spineTarget {};
    std::array<double, kMaxSpineTaps> spineFade {};
    std::array<double, kMaxSpineTaps> tapDelay {};
};
} // namespace necro
