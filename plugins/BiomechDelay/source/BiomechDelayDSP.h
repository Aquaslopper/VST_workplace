#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace biomech
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kMaxDelayMs = 2000.0;
constexpr double kFeedbackClipCeiling = 0.45; // -6.9 dBFS static bound inside feedback loop
constexpr double kFilterStateCeiling = 2.0;   // Bounded SVF state energy per DSP_RULES.md §4
constexpr double kOutputSafetyClamp = 2.0;    // +6 dBFS hard guard at end of processBlock

inline double sanitizeState(double value) noexcept
{
    return (value >= -100.0 && value <= 100.0) ? value : 0.0;
}

inline double clampFilterState(double value) noexcept
{
    value = sanitizeState(value);
    return std::clamp(value, -kFilterStateCeiling, kFilterStateCeiling);
}

inline double softClipFeedback(double value) noexcept
{
    value = sanitizeState(value);
    return kFeedbackClipCeiling * std::tanh(value / kFeedbackClipCeiling);
}

struct Params
{
    double timeMs = 380.0;
    double feedbackPercent = 45.0;
    double dampingHz = 4500.0;
    double warpRateHz = 0.45;
    double warpDepthPercent = 22.0;
    double ghostMixPercent = 0.0;
    double ghostFreqHz = 180.0;
    double gritPercent = 18.0;
    double spreadPercent = 50.0;
    double mixPercent = 35.0;
};

struct ChannelState
{
    std::vector<double> buffer;
    std::size_t writeIndex = 0;

    // 1st-order DC blocker (15 Hz highpass) inside feedback loop
    double dcX1 = 0.0;
    double dcY1 = 0.0;

    // 1-pole TPT lowpass damping filter inside feedback loop
    double lpState = 0.0;

    // Smoothed delay time in samples (~20 Hz lowpass)
    double smoothedDelaySamples = 1.0;

    // LFO and Ghost ring-mod carrier phases
    double warpPhase = 0.0;
    double ghostPhase = 0.0;

    void reset() noexcept
    {
        std::fill(buffer.begin(), buffer.end(), 0.0);
        writeIndex = 0;
        dcX1 = 0.0;
        dcY1 = 0.0;
        lpState = 0.0;
        warpPhase = 0.0;
        ghostPhase = 0.0;
    }
};

class BiomechDelayDSP
{
public:
    void prepare(double sampleRate, int /*maxBlockSize*/, int numChannels)
    {
        sampleRate_ = std::max(8000.0, sampleRate);
        const auto maxDelaySamples = static_cast<std::size_t>(
            std::ceil(sampleRate_ * (kMaxDelayMs * 0.001 + 0.03))) + 4; // margin for LFO warp

        const auto channels = static_cast<std::size_t>(std::clamp(numChannels, 1, 2));
        channels_.resize(channels);
        for (std::size_t ch = 0; ch < channels_.size(); ++ch)
        {
            channels_[ch].buffer.assign(maxDelaySamples, 0.0);
            channels_[ch].reset();
            channels_[ch].smoothedDelaySamples = msToSamples(380.0);
            channels_[ch].warpPhase = (ch == 1) ? 0.25 : 0.0;
            channels_[ch].ghostPhase = (ch == 1) ? 0.125 : 0.0;
        }

        // 15 Hz DC blocker coefficient
        dcCoeff_ = std::exp(-kTwoPi * 15.0 / sampleRate_);
        // ~20 Hz delay-time smoother
        delaySmoothCoeff_ = 1.0 - std::exp(-kTwoPi * 20.0 / sampleRate_);
        prepared_ = true;
    }

    void reset() noexcept
    {
        for (auto& ch : channels_)
        {
            ch.reset();
            ch.smoothedDelaySamples = msToSamples(380.0);
        }
        channels_[0].warpPhase = 0.0;
        channels_[0].ghostPhase = 0.0;
        if (channels_.size() > 1)
        {
            channels_[1].warpPhase = 0.25;
            channels_[1].ghostPhase = 0.125;
        }
    }

    void process(double* const* outputs, const double* const* inputs,
                 std::size_t numChannels, std::size_t numSamples,
                 const Params& params) noexcept
    {
        if (!prepared_ || numSamples == 0 || numChannels == 0)
            return;

        const auto activeChannels = std::min(numChannels, channels_.size());
        const double maxSafeDelay = static_cast<double>(channels_[0].buffer.size() - 3);
        const double baseDelaySamples = std::clamp(msToSamples(params.timeMs), 1.0, maxSafeDelay);

        const double feedback = std::clamp(params.feedbackPercent * 0.01, 0.0, 1.0);
        const double dampingHz = std::clamp(params.dampingHz, 20.0, sampleRate_ * 0.45);
        const double g = std::tan(kPi * dampingHz / sampleRate_);
        const double lpCoeff = g / (1.0 + g);

        const double warpRate = std::clamp(params.warpRateHz, 0.0, 20.0);
        const double warpInc = warpRate / sampleRate_;
        // Up to +/- 14 ms pitch-warping drift
        const double warpMaxSamples = sampleRate_ * 0.014 * std::clamp(params.warpDepthPercent * 0.01, 0.0, 1.0);

        const double ghostMix = std::clamp(params.ghostMixPercent * 0.01, 0.0, 1.0);
        const double ghostFreq = std::clamp(params.ghostFreqHz, 1.0, sampleRate_ * 0.45);
        const double ghostInc = ghostFreq / sampleRate_;

        const double grit = std::clamp(params.gritPercent * 0.01, 0.0, 1.0);
        const double spread = std::clamp(params.spreadPercent * 0.01, 0.0, 1.0);
        const double mix = std::clamp(params.mixPercent * 0.01, 0.0, 1.0);
        const double dryMix = 1.0 - mix;

        std::array<double, 2> readSamples { 0.0, 0.0 };
        std::array<double, 2> drySamples { 0.0, 0.0 };

        for (std::size_t i = 0; i < numSamples; ++i)
        {
            // Step 1: Read from ring buffer, DC block, TPT lowpass, weird modifiers
            for (std::size_t ch = 0; ch < activeChannels; ++ch)
            {
                auto& state = channels_[ch];
                drySamples[ch] = sanitizeState(inputs[ch][i]);

                const double lfo = std::sin(state.warpPhase * kTwoPi);
                state.warpPhase += warpInc;
                if (state.warpPhase >= 1.0)
                    state.warpPhase -= 1.0;

                const double targetDelay = std::clamp(baseDelaySamples + lfo * warpMaxSamples, 1.0, maxSafeDelay);
                state.smoothedDelaySamples += delaySmoothCoeff_ * (targetDelay - state.smoothedDelaySamples);

                // Linear interpolation (non-boosting)
                const double readPos = static_cast<double>(state.writeIndex) - state.smoothedDelaySamples;
                const double bufSize = static_cast<double>(state.buffer.size());
                double wrapped = readPos;
                if (wrapped < 0.0)
                    wrapped += bufSize;

                const auto idx0 = static_cast<std::size_t>(wrapped) % state.buffer.size();
                const auto idx1 = (idx0 + 1) % state.buffer.size();
                const double frac = wrapped - std::floor(wrapped);
                const double delayedRaw = sanitizeState(
                    state.buffer[idx0] + frac * (state.buffer[idx1] - state.buffer[idx0]));

                // Step 2: 1st-order highpass DC blocker (15 Hz) inside loop
                const double dcOut = sanitizeState(delayedRaw - state.dcX1 + dcCoeff_ * state.dcY1);
                state.dcX1 = delayedRaw;
                state.dcY1 = clampFilterState(dcOut);

                // Step 3: TPT 1-pole lowpass damping filter with bounded state
                const double v = lpCoeff * (dcOut - state.lpState);
                const double lpOut = v + state.lpState;
                state.lpState = clampFilterState(lpOut + v);

                // Weird modifier: biomechanical Ghost ring-modulator inside loop
                const double ghostCarrier = std::sin(state.ghostPhase * kTwoPi);
                state.ghostPhase += ghostInc;
                if (state.ghostPhase >= 1.0)
                    state.ghostPhase -= 1.0;
                const double ghosted = lpOut * (1.0 - ghostMix + ghostMix * ghostCarrier);

                // Weird modifier: subtle exoskeleton wavefold/saturation
                const double folded = (grit > 0.0)
                    ? (ghosted * (1.0 - grit) + std::sin(ghosted * (1.0 + grit * 2.5)) * 0.65 * grit)
                    : ghosted;

                readSamples[ch] = sanitizeState(folded);
            }

            // Step 4 & 5: Crossfeed (spread), soft-clip feedback product, sum with input, write back
            for (std::size_t ch = 0; ch < activeChannels; ++ch)
            {
                auto& state = channels_[ch];
                double fbSource = readSamples[ch];
                if (activeChannels == 2 && spread > 0.0)
                {
                    const std::size_t other = 1 - ch;
                    fbSource = readSamples[ch] * (1.0 - spread * 0.5) + readSamples[other] * (spread * 0.5);
                }

                const double fbClipped = softClipFeedback(fbSource * feedback);
                state.buffer[state.writeIndex] = sanitizeState(drySamples[ch] + fbClipped);
                state.writeIndex = (state.writeIndex + 1) % state.buffer.size();

                const double wet = readSamples[ch];
                const double out = drySamples[ch] * dryMix + wet * mix;
                outputs[ch][i] = std::clamp(sanitizeState(out), -kOutputSafetyClamp, kOutputSafetyClamp);
            }
        }
    }

private:
    double msToSamples(double ms) const noexcept
    {
        return ms * 0.001 * sampleRate_;
    }

    double sampleRate_ = 48000.0;
    double dcCoeff_ = 0.998;
    double delaySmoothCoeff_ = 0.0026;
    std::vector<ChannelState> channels_;
    bool prepared_ = false;
};

} // namespace biomech
